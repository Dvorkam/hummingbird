#include "core/utils/PathEncoding.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include "test_utils/NonAsciiNames.h"
#include "test_utils/ScopedEnv.h"

// Paths and environment values cross module boundaries as UTF-8 and are
// converted in one place (PathEncoding.h). Before this the browser died with an
// uncaught exception when its folder or %TEMP% held a non-ASCII character.

namespace {
namespace fs = std::filesystem;
using Hummingbird::Core::Utils::environment_variable;
using Hummingbird::Core::Utils::path_from_utf8;
using Hummingbird::Core::Utils::path_to_utf8;
using Hummingbird::Core::Utils::utf16_to_utf8;
using Hummingbird::Core::Utils::utf8_to_utf16;
using Hummingbird::Test::EnvVarGuard;
using Hummingbird::Test::kCzechName;
using Hummingbird::Test::kLatin1Name;
using Hummingbird::Test::kNonAsciiName;
using Hummingbird::Test::kNonBmpName;

fs::path scratch_directory(const std::string& tag) {
    std::error_code ec;
    fs::path dir = fs::temp_directory_path(ec) / path_from_utf8("hb-pathencoding-" + tag);
    fs::remove_all(dir, ec);
    return dir;
}
}  // namespace

TEST(PathEncodingTest, Utf16ConversionIsExactForEachKindOfCharacter) {
    EXPECT_EQ(utf8_to_utf16(kLatin1Name), u"caf\u00E9");
    EXPECT_EQ(utf8_to_utf16(kCzechName), u"\u0159epa");
    EXPECT_EQ(utf8_to_utf16(kNonBmpName), std::u16string({char16_t{0xD83D}, char16_t{0xDE00}}));
    EXPECT_EQ(utf8_to_utf16(""), u"");

    for (const std::string& name : {kLatin1Name, kCzechName, kNonBmpName, kNonAsciiName, std::string("plain")}) {
        EXPECT_EQ(utf16_to_utf8(utf8_to_utf16(name)), name);
    }
}

TEST(PathEncodingTest, IllFormedInputBecomesTheReplacementCharacterAndNeverThrows) {
    // "caf" + 0xE9 is what `path.string()` returned for the folder "cafe-acute"
    // on a Western Windows: code-page bytes, not UTF-8.
    EXPECT_EQ(utf8_to_utf16("caf\xE9"), u"caf\uFFFD");
    EXPECT_EQ(utf8_to_utf16("\xF0\x9F\x98"), u"\uFFFD\uFFFD\uFFFD");  // truncated: one per rejected byte
    EXPECT_EQ(utf8_to_utf16("a\xC0\xAF"), u"a\uFFFD\uFFFD");          // overlong "/"

    const std::string replacement = "\xEF\xBF\xBD";
    EXPECT_EQ(utf16_to_utf8(std::u16string({u'a', char16_t{0xD83D}})), "a" + replacement);            // high, no low
    EXPECT_EQ(utf16_to_utf8(std::u16string({char16_t{0xDE00}, u'b'})), replacement + "b");            // low alone
    EXPECT_EQ(utf16_to_utf8(std::u16string({char16_t{0xD83D}, char16_t{0xD83D}, char16_t{0xDE00}})),  // high, pair
              replacement + kNonBmpName);
    EXPECT_EQ(utf16_to_utf8(std::u16string(1, u'\0')), std::string(1, '\0'));

    EXPECT_NO_THROW({
        const fs::path path = path_from_utf8("C:/caf\xE9/x.ttf");
        (void)path_to_utf8(path);
    });
}

TEST(PathEncodingTest, PathsRoundTripThroughUtf8) {
    for (const std::string& name : {kLatin1Name, kCzechName, kNonBmpName, kNonAsciiName}) {
        const std::string text = "some/dir/" + name + "/file-" + name + ".ttf";
        const fs::path path = path_from_utf8(text);
        EXPECT_EQ(path_to_utf8(path), text) << name;
        EXPECT_EQ(path_to_utf8(path.filename()), "file-" + name + ".ttf");
#ifdef _WIN32
        // The path holds the characters themselves, not their UTF-8 bytes read
        // in the code page.
        const std::u16string wide = utf8_to_utf16(text);
        EXPECT_EQ(path.native(), std::wstring(wide.begin(), wide.end()));
#else
        EXPECT_EQ(path.native(), text);  // bytes in, bytes out
#endif
    }
    EXPECT_TRUE(path_from_utf8("").empty());
    EXPECT_EQ(path_to_utf8(fs::path()), "");
}

// The names reach the real filesystem: a file created through a converted path
// is the file a directory listing reports under the same UTF-8 name.
TEST(PathEncodingTest, AConvertedPathNamesTheSameFileOnDisk) {
    const fs::path dir = scratch_directory("disk") / path_from_utf8(kNonAsciiName);
    std::error_code ec;
    ASSERT_TRUE(fs::create_directories(dir, ec)) << ec.message();
    const std::string file_name = kCzechName + "-" + kLatin1Name + ".txt";
    { std::ofstream(dir / path_from_utf8(file_name), std::ios::binary) << "x"; }

    const std::string as_text = path_to_utf8(dir / path_from_utf8(file_name));
    EXPECT_TRUE(fs::exists(path_from_utf8(as_text), ec));

    int seen = 0;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        ++seen;
        EXPECT_EQ(path_to_utf8(entry.path().filename()), file_name);
    }
    EXPECT_EQ(seen, 1);
    fs::remove_all(scratch_directory("disk"), ec);
}

TEST(PathEncodingTest, EnvironmentValuesAreReadAsUtf8) {
    for (const std::string& name : {kLatin1Name, kCzechName, kNonBmpName, kNonAsciiName}) {
        // On Windows `getenv` returned "C:/Users/Dvorak" for a user named
        // Dvorak-with-r-caron: a different directory.
        const std::string value = "C:\\Users\\" + name + "\\AppData\\Local";
        EnvVarGuard guard("HB_TEST_PATH_ENCODING", value);
        EXPECT_EQ(environment_variable("HB_TEST_PATH_ENCODING"), value);
    }
}

TEST(PathEncodingTest, AnUnsetOrEmptyVariableReadsAsEmpty) {
    EnvVarGuard unset("HB_TEST_PATH_ENCODING", std::nullopt);
    EXPECT_EQ(environment_variable("HB_TEST_PATH_ENCODING"), "");
    EnvVarGuard empty("HB_TEST_PATH_ENCODING", std::string());
    EXPECT_EQ(environment_variable("HB_TEST_PATH_ENCODING"), "");
    EXPECT_EQ(environment_variable(""), "");
    EXPECT_EQ(environment_variable(nullptr), "");
}

// A guard puts back exactly what was there, non-ASCII included.
TEST(PathEncodingTest, TheTestEnvGuardRestoresANonAsciiValue) {
    EnvVarGuard outer("HB_TEST_PATH_ENCODING", kNonAsciiName);
    {
        EnvVarGuard inner("HB_TEST_PATH_ENCODING", std::string("plain"));
        EXPECT_EQ(environment_variable("HB_TEST_PATH_ENCODING"), "plain");
    }
    EXPECT_EQ(environment_variable("HB_TEST_PATH_ENCODING"), kNonAsciiName);
}
