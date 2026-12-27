#include <gtest/gtest.h>

#include <cctype>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/platform_api/IImageDecoder.h"
#include "core/platform_api/ImageDecoderFactory.h"
#include "platform/decoders/SvgImageDecoder.h"
#include "test_utils/SvgLocalFileProbe.h"

namespace {
std::string to_bytes(const unsigned char* data, size_t size) {
    return std::string(reinterpret_cast<const char*>(data), size);
}

void expect_decodes(const unsigned char* data, size_t size) {
    auto decoder = Hummingbird::create_image_decoder();
    ASSERT_NE(decoder, nullptr);

    std::string bytes = to_bytes(data, size);
    auto bitmap = decoder->decode(std::string_view(bytes));
    ASSERT_TRUE(bitmap.has_value());
    EXPECT_EQ(bitmap->width, 1);
    EXPECT_EQ(bitmap->height, 1);
    EXPECT_GT(bitmap->stride, 0);
    EXPECT_EQ(bitmap->format, Hummingbird::PixelFormat::BGRA32);
    EXPECT_FALSE(bitmap->pixels.empty());
}

using Hummingbird::Test::kRedPixelPng;

constexpr unsigned char kGifData[] = {
    0x47, 0x49, 0x46, 0x38, 0x37, 0x61, 0x01, 0x00, 0x01, 0x00, 0x81, 0x00, 0x00, 0xff, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x01, 0x00, 0x00, 0x08, 0x04, 0x00, 0x01, 0x04, 0x04, 0x00, 0x3b,
};

constexpr unsigned char kWebpData[] = {
    0x52, 0x49, 0x46, 0x46, 0x3c, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x20, 0x30,
    0x00, 0x00, 0x00, 0xd0, 0x01, 0x00, 0x9d, 0x01, 0x2a, 0x01, 0x00, 0x01, 0x00, 0x01, 0x40, 0x26, 0x25,
    0xa0, 0x02, 0x74, 0xba, 0x01, 0xf8, 0x00, 0x03, 0xb0, 0x00, 0xfe, 0xf2, 0xeb, 0x7f, 0xfc, 0xd8, 0x15,
    0xcd, 0x73, 0xef, 0xf7, 0xff, 0xd2, 0xe0, 0xfd, 0x2e, 0x0f, 0xd2, 0xe0, 0xff, 0xd2, 0x90, 0x00, 0x00,
};

constexpr unsigned char kJpegData[] = {
    0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00,
    0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x08, 0x06, 0x06, 0x07, 0x06, 0x05, 0x08, 0x07, 0x07, 0x07, 0x09, 0x09, 0x08,
    0x0a, 0x0c, 0x14, 0x0d, 0x0c, 0x0b, 0x0b, 0x0c, 0x19, 0x12, 0x13, 0x0f, 0x14, 0x1d, 0x1a, 0x1f, 0x1e, 0x1d, 0x1a,
    0x1c, 0x1c, 0x20, 0x24, 0x2e, 0x27, 0x20, 0x22, 0x2c, 0x23, 0x1c, 0x1c, 0x28, 0x37, 0x29, 0x2c, 0x30, 0x31, 0x34,
    0x34, 0x34, 0x1f, 0x27, 0x39, 0x3d, 0x38, 0x32, 0x3c, 0x2e, 0x33, 0x34, 0x32, 0xff, 0xdb, 0x00, 0x43, 0x01, 0x09,
    0x09, 0x09, 0x0c, 0x0b, 0x0c, 0x18, 0x0d, 0x0d, 0x18, 0x32, 0x21, 0x1c, 0x21, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32,
    0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32,
    0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32,
    0x32, 0x32, 0x32, 0x32, 0x32, 0x32, 0xff, 0xc0, 0x00, 0x11, 0x08, 0x00, 0x01, 0x00, 0x01, 0x03, 0x01, 0x22, 0x00,
    0x02, 0x11, 0x01, 0x03, 0x11, 0x01, 0xff, 0xc4, 0x00, 0x1f, 0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a,
    0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x10, 0x00, 0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05, 0x05, 0x04, 0x04, 0x00,
    0x00, 0x01, 0x7d, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07,
    0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62,
    0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37,
    0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a,
    0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85,
    0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6,
    0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7,
    0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7,
    0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xff, 0xc4, 0x00, 0x1f, 0x01, 0x00,
    0x03, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03,
    0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x11, 0x00, 0x02, 0x01, 0x02, 0x04, 0x04,
    0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00, 0x01, 0x02, 0x77, 0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31,
    0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09,
    0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a,
    0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a,
    0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75,
    0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96,
    0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7,
    0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8,
    0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9,
    0xfa, 0xff, 0xda, 0x00, 0x0c, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00, 0xe2, 0xe8, 0xa2, 0x8a,
    0xf9, 0x93, 0xf7, 0x13, 0xff, 0xd9,
};

constexpr char kSvgData[] =
    R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="1" height="1"><rect width="1" height="1" fill="red"/></svg>)SVG";
}  // namespace

TEST(ImageDecoderTest, DecodesPngFixture) {
    expect_decodes(kRedPixelPng, sizeof(kRedPixelPng));
}

TEST(ImageDecoderTest, DecodesGifFixture) {
    expect_decodes(kGifData, sizeof(kGifData));
}

TEST(ImageDecoderTest, DecodesWebpFixture) {
    expect_decodes(kWebpData, sizeof(kWebpData));
}

TEST(ImageDecoderTest, DecodesJpegFixture) {
    expect_decodes(kJpegData, sizeof(kJpegData));
}

TEST(ImageDecoderTest, DecodesSvgFixture) {
    expect_decodes(reinterpret_cast<const unsigned char*>(kSvgData), sizeof(kSvgData) - 1);
}

// An SVG file does not have to open with its root element, and every prologue
// below was being rejected — the sniffer only scanned for `<svg` when the file
// started with `<?xml`. Everything else went to SDL_image's much weaker parser
// and failed, which is 830 "Couldn't parse SVG image" warnings in a single
// browsing sweep and a missing icon for each one.
TEST(ImageDecoderTest, DecodesSvgBehindTheUsualPrologues) {
    const char* prologues[] = {
        // Inkscape and most editors emit this pair.
        R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1//EN" "http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd">
<svg xmlns="http://www.w3.org/2000/svg" width="1" height="1"><rect width="1" height="1" fill="red"/></svg>)",
        // A doctype with no XML declaration in front of it.
        R"(<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1//EN" "http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd">
<svg xmlns="http://www.w3.org/2000/svg" width="1" height="1"><rect width="1" height="1" fill="red"/></svg>)",
        // A licence header, which optimisers routinely leave in place.
        R"(<!-- Generator: some tool. Licensed under MIT. -->
<svg xmlns="http://www.w3.org/2000/svg" width="1" height="1"><rect width="1" height="1" fill="red"/></svg>)",
        // Leading whitespace and a BOM are both already handled; assert it.
        "\xEF\xBB\xBF\n  <svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" height=\"1\">"
        "<rect width=\"1\" height=\"1\" fill=\"red\"/></svg>",
    };

    auto decoder = Hummingbird::create_image_decoder();
    ASSERT_NE(decoder, nullptr);
    for (const char* svg : prologues) {
        const auto decoded = decoder->decode(std::string_view(svg));
        ASSERT_TRUE(decoded.has_value()) << "not recognised as SVG:\n" << svg;
        EXPECT_GT(decoded->width, 0);
        EXPECT_GT(decoded->height, 0);
    }
}

// The trap the widened sniffing has to avoid. An HTML page routinely opens with
// `<!DOCTYPE html>` and contains an inline `<svg>` icon somewhere below; a
// sniffer that scanned after ANY doctype would decode a whole document as an
// image. The doctype has to name svg itself.
TEST(ImageDecoderTest, AnHtmlPageContainingInlineSvgIsNotDecodedAsAnImage) {
    const char* html =
        "<!DOCTYPE html>\n<html><body><p>Not an image.</p>"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" height=\"1\"><rect width=\"1\" height=\"1\"/></svg>"
        "</body></html>";

    auto decoder = Hummingbird::create_image_decoder();
    ASSERT_NE(decoder, nullptr);
    EXPECT_FALSE(decoder->decode(std::string_view(html)).has_value())
        << "an HTML document must not be decoded as an SVG image";
}

// --- T-SVG-IMAGE-LOCAL-FILE-1: an SVG must not paint a local file -----------
//
// lunasvg opens any `<image href>` that is not `data:` with fopen. These tests
// put a real red PNG on disk and point SVG hrefs at it in every form fopen
// accepts; with the guard removed, each of them paints red.
namespace {
using Hummingbird::Platform::SvgImageDecoder;
using Hummingbird::Test::has_opaque_pixel;
using Hummingbird::Test::kRedPixelPngDataUrl;
using Hummingbird::Test::LocalPngProbe;
using Hummingbird::Test::svg_with_image;

std::optional<Hummingbird::ImageBitmap> decode_svg(std::string_view svg) {
    auto decoder = Hummingbird::create_image_decoder();
    if (!decoder) {
        return std::nullopt;
    }
    return decoder->decode(svg);
}

std::string quoted_href(std::string_view value) {
    return "href=\"" + std::string(value) + "\"";
}

// `&#NN;` for the first byte: the path exists only after entity decoding,
// which lunasvg does before it opens the file.
std::string entity_encode_first(std::string_view value) {
    return "&#" + std::to_string(static_cast<unsigned char>(value.front())) + ";" + std::string(value.substr(1));
}

bool contains_href_ci(std::string markup) {
    for (char& ch : markup) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return markup.find("href") != std::string::npos;
}

void expect_paints_nothing(const std::string& svg, std::string_view label) {
    const auto bitmap = decode_svg(svg);
    ASSERT_TRUE(bitmap.has_value()) << label << ": the SVG itself must still decode\n" << svg;
    EXPECT_FALSE(has_opaque_pixel(*bitmap)) << label << ": the local file was read and painted\n" << svg;
}
}  // namespace

// The positive control every blocked case below is measured against: the same
// red pixel delivered as `data:` must still paint.
TEST(SvgLocalFileTest, ADataImageStillPaints) {
    const std::vector<std::string> attributes = {quoted_href(kRedPixelPngDataUrl),
                                                 "xlink:href='" + std::string(kRedPixelPngDataUrl) + "'"};
    for (const auto& attribute : attributes) {
        const auto bitmap = decode_svg(svg_with_image(attribute));
        ASSERT_TRUE(bitmap.has_value()) << attribute;
        EXPECT_TRUE(has_opaque_pixel(*bitmap)) << "a data: image must still paint: " << attribute;
    }
}

TEST(SvgLocalFileTest, AnAbsoluteLocalPathPaintsNothing) {
    const LocalPngProbe probe(std::filesystem::temp_directory_path() / "hb-svg-local-file-probe.png");
    ASSERT_TRUE(probe.written());
    const std::string generic = probe.path().generic_string();
    const std::string native = probe.path().string();

    const std::vector<std::pair<std::string, std::string>> cases = {
        {"forward slashes", quoted_href(generic)},
        {"native separators", quoted_href(native)},
        {"xlink:href", "xlink:" + quoted_href(generic)},
        {"whitespace around =", "href \n=\t'" + generic + "'"},
        {"entity-encoded", quoted_href(entity_encode_first(generic))},
#ifdef _WIN32
        // The Win32 device-path prefix: the UNC-shaped form fopen can always
        // open (a real \\server\share needs a reachable share).
        {"device-path prefix", quoted_href("\\\\?\\" + native)},
#endif
    };
    for (const auto& [label, attribute] : cases) {
        expect_paints_nothing(svg_with_image(attribute), label);
    }
}

TEST(SvgLocalFileTest, ARelativeLocalPathPaintsNothing) {
    // lunasvg resolves a relative href against the process working directory.
    const LocalPngProbe probe(std::filesystem::current_path() / "hb-svg-relative-probe.png");
    ASSERT_TRUE(probe.written());
    expect_paints_nothing(svg_with_image(quoted_href("hb-svg-relative-probe.png")), "bare name");
    expect_paints_nothing(svg_with_image(quoted_href("./hb-svg-relative-probe.png")), "dot-relative");
}

// A look-alike `href='` inside a comment or another attribute's value, whose
// would-be value (up to the next `'`) spans the real attribute, must not make
// the scan skip that real attribute.
TEST(SvgLocalFileTest, LookAlikeHrefTextCannotHideARealOne) {
    const LocalPngProbe probe(std::filesystem::temp_directory_path() / "hb-svg-local-file-probe-2.png");
    ASSERT_TRUE(probe.written());
    const std::string path = probe.path().generic_string();
    const std::string svg_open = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"4\" height=\"4\">";
    expect_paints_nothing(
        svg_open + "<!-- href='--><image width=\"4\" height=\"4\" href=\"" + path + "\"/><!-- ' --></svg>",
        "spanned from a comment");
    expect_paints_nothing(
        svg_open + "<image class=\"href='\" width=\"4\" height=\"4\" href=\"" + path + "\" data-x=\"'\"/></svg>",
        "spanned from another attribute's value");
}

// The rule itself, including the forms fopen happens not to open on this
// machine (URLs, a real UNC share) and the casing lunasvg ignores today: the
// guard must rely on neither.
TEST(SvgLocalFileTest, ScrubBlocksEveryHrefThatIsNotDataOrAFragment) {
    const std::vector<std::string> blocked = {
        quoted_href("C:/Users/someone/secret.png"),
        quoted_href("C:\\Users\\someone\\secret.png"),
        quoted_href("/etc/passwd"),
        quoted_href("secret.png"),
        quoted_href("../../secret.png"),
        quoted_href("file:///C:/Users/someone/secret.png"),
        quoted_href("\\\\attacker\\share\\x.png"),
        quoted_href("//attacker/share/x.png"),
        quoted_href("\\\\?\\C:\\secret.png"),
        quoted_href("http://example.com/x.png"),
        quoted_href("https://example.com/x.png"),
        "HREF=\"C:/secret.png\"",
        "xlink:HRef=\"C:/secret.png\"",
        "href \r\n=\f '/etc/passwd'",
        quoted_href("&#67;:/secret.png"),
        quoted_href("&#100;ata:image/png;base64,AAAA"),  // fail closed: data: only after entity decoding
        quoted_href(" data:image/png;base64,AAAA"),      // lunasvg's <image> would fopen(" data:...")
        quoted_href("DATA:image/png;base64,AAAA"),       // lunasvg's data: test is case-sensitive
        quoted_href("#a/../../secret.png"),
        quoted_href("#C:secret.png"),
        quoted_href("#&#47;secret.png"),
        quoted_href("#\\\\attacker\\share"),
        quoted_href(""),
    };
    for (const auto& attribute : blocked) {
        const auto scrub = SvgImageDecoder::scrub_external_references(svg_with_image(attribute));
        EXPECT_EQ(scrub.blocked, 1u) << attribute;
        EXPECT_FALSE(contains_href_ci(scrub.markup)) << "lunasvg would still see an href: " << scrub.markup;
    }
}

TEST(SvgLocalFileTest, ScrubKeepsDataAndFragmentReferences) {
    const std::vector<std::string> kept = {
        quoted_href(kRedPixelPngDataUrl),
        "xlink:href='data:,x'",
        quoted_href("#icon"),
        "xlink:href=\"#grad-1.a_b\"",
        "class=\"hrefs-are-fine-in-other-names\"",
    };
    for (const auto& attribute : kept) {
        const std::string svg = svg_with_image(attribute);
        const auto scrub = SvgImageDecoder::scrub_external_references(svg);
        EXPECT_EQ(scrub.blocked, 0u) << attribute;
        EXPECT_EQ(scrub.markup, svg);
    }
}

// `<use>` follows only same-document references, and those must keep working.
TEST(SvgLocalFileTest, AUseFragmentReferenceStillPaints) {
    for (const std::string name : {"href", "xlink:href"}) {
        const std::string svg =
            "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" "
            "width=\"4\" height=\"4\"><defs><rect id=\"r\" width=\"4\" height=\"4\" fill=\"red\"/></defs><use " +
            name + "=\"#r\"/></svg>";
        const auto bitmap = decode_svg(svg);
        ASSERT_TRUE(bitmap.has_value()) << name;
        EXPECT_TRUE(has_opaque_pixel(*bitmap)) << name << "=\"#r\" must still paint the referenced rect";
    }
}
