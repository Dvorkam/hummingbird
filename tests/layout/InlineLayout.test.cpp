#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "core/platform_api/IImageDecoder.h"
#include "html/HtmlAttributeNames.h"
#include "html/HtmlParser.h"
#include "layout/TreeBuilder.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/replaced/RenderImage.h"
#include "layout/replaced/RenderSvg.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "test_utils/LayoutInvariants.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Layout;
using namespace Hummingbird::DOM;
using namespace Hummingbird::Css;
namespace Attr = Hummingbird::Html::AttributeNames;
using Hummingbird::ImageBitmap;
using Hummingbird::PixelFormat;

namespace {
const RenderObject* find_child_by_tag(const RenderObject& parent, std::string_view tag) {
    for (const auto& child : parent.get_children()) {
        auto* element = dynamic_cast<const Element*>(child->get_dom_node());
        if (element && element->get_tag_name() == tag) {
            return child.get();
        }
    }
    return nullptr;
}
}  // namespace

TEST(InlineLayoutTest, LaysOutInlineFlowOnSingleLine) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    p->append_child(DomFactory::create_text(arena, "Hello "));
    auto strong = DomFactory::create_element(arena, "strong");
    strong->append_child(DomFactory::create_text(arena, "World"));
    p->append_child(std::move(strong));
    p->append_child(DomFactory::create_text(arena, "!"));
    body->append_child(std::move(p));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    ASSERT_EQ(render_root->get_children().size(), 1u);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 300, 200};
    render_root->layout(context, viewport);

    const auto& para = render_root->get_children()[0];
    ASSERT_EQ(para->get_children().size(), 3u);
    const auto& first = para->get_children()[0]->get_rect();
    const auto& second = para->get_children()[1]->get_rect();
    const auto& third = para->get_children()[2]->get_rect();

    EXPECT_FLOAT_EQ(first.x, 0.0f);
    EXPECT_FLOAT_EQ(second.x, first.x + first.width);
    EXPECT_FLOAT_EQ(third.x, second.x + second.width);
    EXPECT_FLOAT_EQ(first.y, second.y);
    EXPECT_FLOAT_EQ(second.y, third.y);
}

TEST(InlineLayoutTest, IndentsListsPerUserAgentDefaults) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto ul = DomFactory::create_element(arena, "ul");
    ul->append_child(DomFactory::create_element(arena, "li"));
    auto ol = DomFactory::create_element(arena, "ol");
    ol->append_child(DomFactory::create_element(arena, "li"));
    body->append_child(std::move(ul));
    body->append_child(std::move(ol));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    ASSERT_EQ(render_root->get_children().size(), 2u);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 400, 300};
    render_root->layout(context, viewport);

    const auto& ul_box = render_root->get_children()[0];
    ASSERT_EQ(ul_box->get_children().size(), 1u);
    EXPECT_FLOAT_EQ(ul_box->get_children()[0]->get_rect().x, 20.0f);

    const auto& ol_box = render_root->get_children()[1];
    ASSERT_EQ(ol_box->get_children().size(), 1u);
    EXPECT_FLOAT_EQ(ol_box->get_children()[0]->get_rect().x, 20.0f);
}

TEST(InlineLayoutTest, GreedyWrapsInlineTextWithinWidth) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    // "HelloHello" (10 chars) at 8px each = 80px > 60px available forces wrap.
    p->append_child(DomFactory::create_text(arena, "Hello Hello"));
    body->append_child(std::move(p));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 60, 200};
    render_root->layout(context, viewport);

    const auto& para = render_root->get_children()[0];
    ASSERT_EQ(para->get_children().size(), 1u);
    const auto& text_rect = para->get_children()[0]->get_rect();

    // Wrapped: width should not exceed available width and height should include two lines (2 * 16px).
    EXPECT_LE(text_rect.width, viewport.width);
    EXPECT_GE(text_rect.height, 32.0f);
}

// `text-overflow: ellipsis` on a block's inline content cuts the text at a
// CHARACTER boundary. The inline path kept its own copy of the ellipsis loop,
// and that copy appended one BYTE at a time, so a cut landing inside a two-byte
// character painted half of it -- invalid UTF-8 -- in front of the "...".
//
// "\xC4\x8D" is U+010D (c with caron), two bytes. The test context measures
// 8px per byte at the default 16px font, so each character is 16px and "..."
// is 24px: in 52px one character fits with its ellipsis (40px), and a byte
// loop takes one more byte (48px) before the next one (56px) overflows.
TEST(InlineLayoutTest, AnInlineEllipsisNeverSplitsAMultiByteCharacter) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto div = DomFactory::create_element(arena, "div");
    div->append_child(DomFactory::create_text(arena, "\xC4\x8D\xC4\x8D\xC4\x8D\xC4\x8D\xC4\x8D\xC4\x8D"));
    body->append_child(std::move(div));

    Parser parser(
        "body, div { margin: 0; padding: 0; } "
        "div { width: 52px; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    Hummingbird::Test::TestGraphicsContext context;
    render_root->layout(context, Rect{0, 0, 400, 200});

    const auto& block = render_root->get_children()[0];
    ASSERT_EQ(block->get_children().size(), 1u);
    block->get_children()[0]->paint_self(context, {0.0f, 0.0f});

    ASSERT_FALSE(context.drawn_texts.empty());
    EXPECT_EQ(context.drawn_texts.back(), "\xC4\x8D...") << "the cut landed inside a character";
}

TEST(InlineLayoutTest, PreservesSpacesAroundInlineElements) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    p->append_child(DomFactory::create_text(arena, "Hello "));
    auto a = DomFactory::create_element(arena, "a");
    a->append_child(DomFactory::create_text(arena, "link"));
    p->append_child(std::move(a));
    p->append_child(DomFactory::create_text(arena, " world"));
    body->append_child(std::move(p));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    const auto& para = render_root->get_children()[0];
    ASSERT_EQ(para->get_children().size(), 3u);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 200, 200};
    render_root->layout(context, viewport);

    const auto& first = para->get_children()[0]->get_rect();
    const auto& link = para->get_children()[1]->get_rect();
    const auto& last = para->get_children()[2]->get_rect();

    // Expect the link to start after the first text width (includes trailing space)
    EXPECT_GT(link.x, first.x + 0.1f);
    // Expect trailing text to start after link width (space preserved)
    EXPECT_GT(last.x, link.x + link.width - 0.1f);
}

TEST(InlineLayoutTest, ContinuesInlineFlowAfterWrappedText) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    p->append_child(DomFactory::create_text(arena, "Hello Hello Hello "));
    auto code = DomFactory::create_element(arena, "code");
    code->append_child(DomFactory::create_text(arena, "code"));
    p->append_child(std::move(code));
    body->append_child(std::move(p));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 120, 200};
    render_root->layout(context, viewport);

    const auto& para = render_root->get_children()[0];
    ASSERT_EQ(para->get_children().size(), 2u);
    const auto& text_rect = para->get_children()[0]->get_rect();
    const auto& code_rect = para->get_children()[1]->get_rect();

    // Text wraps to two lines (16px line height). Code should continue on the second line.
    EXPECT_FLOAT_EQ(code_rect.y, text_rect.y + 16.0f);
    EXPECT_GT(code_rect.x, 0.0f);
}

TEST(InlineLayoutTest, InlineBoxWithPaddingIsAtomic) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    auto span = DomFactory::create_element(arena, "span");
    span->append_child(DomFactory::create_text(arena, "Hello"));
    p->append_child(std::move(span));
    body->append_child(std::move(p));

    std::string css = "span { padding: 2px; border-width: 1px; border-style: solid; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 300, 200};
    render_root->layout(context, viewport);

    const auto& para = render_root->get_children()[0];
    ASSERT_EQ(para->get_children().size(), 1u);
    const auto& span_box = para->get_children()[0];
    ASSERT_EQ(span_box->get_children().size(), 1u);
    const auto& span_rect = span_box->get_rect();
    const auto& text_rect = span_box->get_children()[0]->get_rect();

    EXPECT_GT(span_rect.width, text_rect.width);
    EXPECT_FLOAT_EQ(span_rect.width, text_rect.width + 6.0f);
}

TEST(InlineLayoutTest, InlineImageUsesAttributeSizeAndFlows) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    p->append_child(DomFactory::create_text(arena, "Hi"));
    auto img = DomFactory::create_element(arena, "img");
    img->set_attribute(Attr::Width, "64");
    img->set_attribute(Attr::Height, "32");
    p->append_child(std::move(img));
    p->append_child(DomFactory::create_text(arena, "!"));
    body->append_child(std::move(p));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 400, 200};
    render_root->layout(context, viewport);

    const auto& para = render_root->get_children()[0];
    ASSERT_EQ(para->get_children().size(), 3u);
    const auto& text_rect = para->get_children()[0]->get_rect();
    const auto& image_rect = para->get_children()[1]->get_rect();
    const auto& bang_rect = para->get_children()[2]->get_rect();

    EXPECT_FLOAT_EQ(image_rect.width, 64.0f);
    EXPECT_FLOAT_EQ(image_rect.height, 32.0f);
    EXPECT_FLOAT_EQ(image_rect.x, text_rect.x + text_rect.width);
    EXPECT_FLOAT_EQ(bang_rect.x, image_rect.x + image_rect.width);
    EXPECT_GT(text_rect.y, image_rect.y);
}

TEST(InlineLayoutTest, InlineSvgUsesAttributeSizeAndFlows) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    p->append_child(DomFactory::create_text(arena, "Hi"));
    auto svg = DomFactory::create_element(arena, "svg");
    svg->set_attribute(Attr::Width, "48");
    svg->set_attribute(Attr::Height, "24");
    p->append_child(std::move(svg));
    p->append_child(DomFactory::create_text(arena, "!"));
    body->append_child(std::move(p));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 400, 200};
    render_root->layout(context, viewport);

    const auto& para = render_root->get_children()[0];
    ASSERT_EQ(para->get_children().size(), 3u);
    const auto& text_rect = para->get_children()[0]->get_rect();
    auto* svg_box = dynamic_cast<RenderSvg*>(para->get_children()[1].get());
    ASSERT_NE(svg_box, nullptr);
    const auto& svg_rect = svg_box->get_rect();
    const auto& bang_rect = para->get_children()[2]->get_rect();

    EXPECT_FLOAT_EQ(svg_rect.width, 48.0f);
    EXPECT_FLOAT_EQ(svg_rect.height, 24.0f);
    EXPECT_FLOAT_EQ(svg_rect.x, text_rect.x + text_rect.width);
    EXPECT_FLOAT_EQ(bang_rect.x, svg_rect.x + svg_rect.width);
    EXPECT_GT(text_rect.y, svg_rect.y);
}

TEST(InlineLayoutTest, InlineImageDefaultsToPlaceholderSize) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    p->append_child(DomFactory::create_element(arena, "img"));
    body->append_child(std::move(p));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 500, 400};
    render_root->layout(context, viewport);

    const auto& para = render_root->get_children()[0];
    ASSERT_EQ(para->get_children().size(), 1u);
    const auto& image_rect = para->get_children()[0]->get_rect();

    EXPECT_FLOAT_EQ(image_rect.width, 300.0f);
    EXPECT_FLOAT_EQ(image_rect.height, 150.0f);
}

TEST(InlineLayoutTest, InlineImageUsesIntrinsicSizeWhenAvailable) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    p->append_child(DomFactory::create_element(arena, "img"));
    body->append_child(std::move(p));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    auto& para = render_root->get_children()[0];
    ASSERT_EQ(para->get_children().size(), 1u);
    auto* image = dynamic_cast<RenderImage*>(para->get_children()[0].get());
    ASSERT_NE(image, nullptr);

    ImageBitmap bitmap;
    bitmap.width = 40;
    bitmap.height = 20;
    bitmap.stride = 160;
    bitmap.format = PixelFormat::PRGB32;
    bitmap.pixels.resize(static_cast<size_t>(bitmap.stride) * bitmap.height);

    // The element names its image; the context is what turns that name back into
    // pixels, exactly as the engine does at paint time.
    const Hummingbird::ResourceRef ref{1, 1};
    image->set_image(ref);

    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Test::StubImageResolver resolver(ref, &bitmap);
    context.set_resource_resolver(&resolver);
    Rect viewport{0, 0, 400, 200};
    render_root->layout(context, viewport);

    const auto& image_rect = image->get_rect();
    EXPECT_FLOAT_EQ(image_rect.width, 40.0f);
    EXPECT_FLOAT_EQ(image_rect.height, 20.0f);
}

namespace {
// Lay out `<body><p><img></p></body>` with the given `img` rule and a 1000x500
// image in a 400px-wide viewport, and return the image's rect. The only
// difference between the two calls in the test below is `display`, so any
// difference in the answer is the inline path disagreeing with the block path.
Rect layout_single_image(std::string_view img_css) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    p->append_child(DomFactory::create_element(arena, "img"));
    body->append_child(std::move(p));

    Parser parser(img_css);
    Stylesheet sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    auto* image = dynamic_cast<RenderImage*>(render_root->get_children()[0]->get_children()[0].get());
    EXPECT_NE(image, nullptr);
    if (!image) {
        return {};
    }

    ImageBitmap bitmap;
    bitmap.width = 1000;
    bitmap.height = 500;
    bitmap.stride = 4000;
    bitmap.format = PixelFormat::PRGB32;
    bitmap.pixels.resize(static_cast<size_t>(bitmap.stride) * bitmap.height);

    const Hummingbird::ResourceRef ref{1, 1};
    image->set_image(ref);

    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Test::StubImageResolver resolver(ref, &bitmap);
    context.set_resource_resolver(&resolver);
    render_root->layout(context, Rect{0, 0, 400, 600});
    return image->get_rect();
}
}  // namespace

// T-LAYOUT-REPLACED-MINMAX-1: `RenderImage::measure_inline` called the sizing
// helper with no containing block at all, while `layout_impl` passed one. So
// `max-width: 100%` — the most common declaration on the web — clamped an
// INLINE image to a literal 100px and the same image as a block to the real
// 400px. The two paths must agree; the block answer is the correct one.
TEST(InlineLayoutTest, InlineImageIsSizedLikeTheSameImageAsABlock) {
    const Rect inline_rect = layout_single_image("img { max-width: 100%; height: auto; }");
    const Rect block_rect = layout_single_image("img { display: block; max-width: 100%; height: auto; }");

    EXPECT_FLOAT_EQ(inline_rect.width, block_rect.width);
    EXPECT_FLOAT_EQ(inline_rect.height, block_rect.height);
    EXPECT_FLOAT_EQ(block_rect.width, 400.0f);
    EXPECT_FLOAT_EQ(block_rect.height, 200.0f);
}

// A containing block that collapsed to zero width is NOT a basis — it is an
// indefinite one, the same rule `RenderImage::layout_impl` has applied since
// story 8.5.1 (`bounds.width > 0.0f`). Getting this wrong is worse than the bug
// it replaced: `max-width: 100%` against a zero basis clamps the image to
// ZERO, so it disappears entirely, where the old bare-magnitude fallback at
// least left it 100px and visible.
//
// This is not hypothetical tidiness. A collapsed container is what a badly
// broken page is MADE of, and those are the pages where an engine's mistakes
// compound: the layout bug that empties the container would turn into a page
// with no images on it at all, which looks like a separate image bug.
TEST(InlineLayoutTest, InlineImageIgnoresAZeroWidthContainingBlock) {
    const Rect inline_rect = layout_single_image("p { width: 0; } img { max-width: 100%; }");
    const Rect block_rect = layout_single_image("p { width: 0; } img { display: block; max-width: 100%; }");

    EXPECT_GT(inline_rect.width, 0.0f) << "the image vanished into a collapsed container";
    EXPECT_FLOAT_EQ(inline_rect.width, block_rect.width)
        << "display changed the image's width in a zero-width container: " << inline_rect.width << " inline against "
        << block_rect.width << " as a block";
}

// The percentage basis must be the containing block, not the image's own box:
// half of the 400px paragraph is 200px, and the intrinsic ratio pulls the
// height along with it.
TEST(InlineLayoutTest, InlineImagePercentWidthResolvesAgainstItsContainingBlock) {
    const Rect rect = layout_single_image("img { width: 50%; }");
    EXPECT_FLOAT_EQ(rect.width, 200.0f);
    EXPECT_FLOAT_EQ(rect.height, 100.0f);
}

TEST(InlineLayoutTest, AlignAttributeCentersInlineText) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    p->set_attribute(Attr::Align, "center");
    p->append_child(DomFactory::create_text(arena, "Hi"));
    body->append_child(std::move(p));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 200, 200};
    render_root->layout(context, viewport);

    const auto& para = render_root->get_children()[0];
    ASSERT_EQ(para->get_children().size(), 1u);
    const auto& text_rect = para->get_children()[0]->get_rect();

    EXPECT_FLOAT_EQ(text_rect.width, 16.0f);
    EXPECT_FLOAT_EQ(text_rect.x, 92.0f);
}

TEST(InlineLayoutTest, TextAlignCssCentersInlineText) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    p->append_child(DomFactory::create_text(arena, "Hi"));
    body->append_child(std::move(p));

    std::string css = "p { text-align: center; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 200, 200};
    render_root->layout(context, viewport);

    const auto& para = render_root->get_children()[0];
    ASSERT_EQ(para->get_children().size(), 1u);
    const auto& text_rect = para->get_children()[0]->get_rect();

    EXPECT_FLOAT_EQ(text_rect.width, 16.0f);
    EXPECT_FLOAT_EQ(text_rect.x, 92.0f);
}

TEST(InlineLayoutTest, NoWrapAttributeKeepsSingleLine) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    p->set_attribute(Attr::NoWrap, "");
    p->append_child(DomFactory::create_text(arena, "Hello Hello"));
    body->append_child(std::move(p));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 60, 200};
    render_root->layout(context, viewport);

    const auto& para = render_root->get_children()[0];
    ASSERT_EQ(para->get_children().size(), 1u);
    const auto& text_rect = para->get_children()[0]->get_rect();

    EXPECT_FLOAT_EQ(text_rect.height, 16.0f);
    EXPECT_GT(text_rect.width, viewport.width);
}

TEST(InlineLayoutTest, NoWrapCssKeepsSingleLine) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    p->append_child(DomFactory::create_text(arena, "Hello Hello"));
    body->append_child(std::move(p));

    std::string css = "p { white-space: nowrap; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 60, 200};
    render_root->layout(context, viewport);

    const auto& para = render_root->get_children()[0];
    ASSERT_EQ(para->get_children().size(), 1u);
    const auto& text_rect = para->get_children()[0]->get_rect();

    EXPECT_FLOAT_EQ(text_rect.height, 16.0f);
    EXPECT_GT(text_rect.width, viewport.width);
}

TEST(InlineLayoutTest, AlignsInlineTextOnBaseline) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    auto big = DomFactory::create_element(arena, "span");
    big->set_attribute(Attr::Class, "big");
    big->append_child(DomFactory::create_text(arena, "Big"));
    auto small = DomFactory::create_element(arena, "span");
    small->set_attribute(Attr::Class, "small");
    small->append_child(DomFactory::create_text(arena, "small"));
    p->append_child(std::move(big));
    p->append_child(DomFactory::create_text(arena, " "));
    p->append_child(std::move(small));
    body->append_child(std::move(p));

    std::string css = ".big { font-size: 24px; } .small { font-size: 12px; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 400, 200};
    render_root->layout(context, viewport);

    const auto& para = render_root->get_children()[0];
    // The space between the two spans is a box of its own (CSS Text 3 §4.1.1,
    // T-TEXT-MISSING-SPACES-1): [0] span, [1] " ", [2] span.
    ASSERT_EQ(para->get_children().size(), 3u);

    const auto& big_span = para->get_children()[0];
    ASSERT_EQ(big_span->get_children().size(), 1u);
    const auto& big_rect = big_span->get_rect();

    const auto& small_span = para->get_children()[2];
    ASSERT_EQ(small_span->get_children().size(), 1u);
    const auto& small_rect = small_span->get_rect();

    EXPECT_GT(small_rect.y, big_rect.y);
}

TEST(InlineLayoutTest, AlignsFormControlsOnSharedBaseline) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto form = DomFactory::create_element(arena, "form");
    form->append_child(DomFactory::create_element(arena, "input"));
    auto button = DomFactory::create_element(arena, "button");
    button->append_child(DomFactory::create_text(arena, "Search"));
    form->append_child(std::move(button));
    body->append_child(std::move(form));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 400, 200};
    render_root->layout(context, viewport);

    const auto& form_box = render_root->get_children()[0];
    const auto* input_box = find_child_by_tag(*form_box, "input");
    const auto* button_box = find_child_by_tag(*form_box, "button");
    ASSERT_NE(input_box, nullptr);
    ASSERT_NE(button_box, nullptr);

    EXPECT_FLOAT_EQ(input_box->get_rect().y, button_box->get_rect().y);
}

TEST(InlineLayoutTest, AlignsInlineBlockOnTextBaseline) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");

    auto big = DomFactory::create_element(arena, "span");
    big->set_attribute(Attr::Class, "big");
    big->append_child(DomFactory::create_text(arena, "Big"));
    p->append_child(std::move(big));
    p->append_child(DomFactory::create_text(arena, " "));

    auto ib = DomFactory::create_element(arena, "span");
    ib->set_attribute(Attr::Class, "ib");
    ib->append_child(DomFactory::create_text(arena, "ib"));
    p->append_child(std::move(ib));

    body->append_child(std::move(p));

    std::string css =
        ".big { font-size: 24px; } .ib { display: inline-block; padding: 2px; border-width: 1px; "
        "border-style: solid; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 400, 200};
    render_root->layout(context, viewport);

    const auto& para = render_root->get_children()[0];
    // The space between the two spans is a box of its own (CSS Text 3 §4.1.1,
    // T-TEXT-MISSING-SPACES-1): [0] span, [1] " ", [2] span.
    ASSERT_EQ(para->get_children().size(), 3u);
    const auto& big_span = para->get_children()[0];
    const auto& ib_span = para->get_children()[2];

    // Inline-block should share the line baseline with surrounding text, which
    // means it sits below larger text runs rather than drifting upward.
    EXPECT_GT(ib_span->get_rect().y, big_span->get_rect().y);
}

TEST(InlineLayoutTest, VerticalAlignTopLiftsInlineTextRun) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");

    auto top = DomFactory::create_element(arena, "span");
    top->set_attribute(Attr::Class, "top");
    top->append_child(DomFactory::create_text(arena, "Top"));
    p->append_child(std::move(top));
    p->append_child(DomFactory::create_text(arena, " "));

    auto baseline = DomFactory::create_element(arena, "span");
    baseline->set_attribute(Attr::Class, "base");
    baseline->append_child(DomFactory::create_text(arena, "base"));
    p->append_child(std::move(baseline));

    body->append_child(std::move(p));

    std::string css =
        ".top { vertical-align: top; line-height: 24px; } "
        ".base { line-height: 10px; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 400, 200};
    render_root->layout(context, viewport);

    const auto& para = render_root->get_children()[0];
    // The space between the two spans is a box of its own (CSS Text 3 §4.1.1,
    // T-TEXT-MISSING-SPACES-1): [0] span, [1] " ", [2] span.
    ASSERT_EQ(para->get_children().size(), 3u);
    const auto& top_span = para->get_children()[0];
    const auto& base_span = para->get_children()[2];

    EXPECT_LT(top_span->get_rect().y, base_span->get_rect().y);
}

// A block-level child of a NON-ATOMIC inline. Found 2026-08-22 by the collapse
// invariant on seznam.cz: 193 distinct images at 0x0, and every chain ended the
// same way — `> a.atm-link[0] > div.w-6[0] > picture.d-block[0]`, an <a> with a
// block-level <div> inside it.
//
// `InlineBox::measure_inline` and `collect_inline_runs` both walk their children
// with `if (auto p = child->Inline())`. A block-level child answers no, so it is
// SKIPPED — not laid out at the wrong size, not laid out at all. Its rect keeps
// the default 0x0, and `finalize_inline_layout` then unions the children's rects,
// so the <a> reports 0 too and the whole subtree is invisible.
//
// Fixed by CSS 2.1 §9.2.1.1 in `TreeBuilder`: the inline is SPLIT and the block
// is hoisted out of it. This test was written disabled, as the reproduction,
// and enabling it is what closed the story.
TEST(InlineLayoutTest, ABlockChildOfAnInlineIsLaidOut) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    auto link = DomFactory::create_element(arena, "a");
    auto box = DomFactory::create_element(arena, "div");
    box->set_attribute("id", "inner");
    box->append_child(DomFactory::create_text(arena, "content"));
    link->append_child(std::move(box));
    p->append_child(std::move(link));
    body->append_child(std::move(p));

    Parser parser("body, p, a { margin: 0; padding: 0; } #inner { display: block; height: 20px; }");
    Stylesheet sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    Hummingbird::Test::TestGraphicsContext context;
    render_root->layout(context, Rect{0, 0, 400, 300});

    const RenderObject* inner = nullptr;
    std::function<void(const RenderObject*)> visit = [&](const RenderObject* node) {
        if (!node || inner) return;
        if (const auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
            if (const auto* id = element->find_attribute("id")) {
                if (*id == "inner") {
                    inner = node;
                    return;
                }
            }
        }
        for (const auto& child : node->get_children()) visit(child.get());
    };
    visit(render_root.get());
    ASSERT_NE(inner, nullptr) << "the block child is not even in the render tree";

    EXPECT_GT(inner->get_rect().width, 0.0f) << "the block child of an inline was never laid out";
    EXPECT_GT(inner->get_rect().height, 0.0f) << "the block child of an inline was never laid out";
}

namespace {
// The render tree as a flat list of tag names in document order, for asserting
// the SHAPE a split produces rather than one box's numbers.
void collect_shape(const RenderObject* node, std::vector<std::string>& out) {
    if (!node) return;
    if (const auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
        out.push_back(std::string(element->get_tag_name()));
    }
    for (const auto& child : node->get_children()) collect_shape(child.get(), out);
}

long count_tag(const std::vector<std::string>& shape, const char* tag) {
    return std::count(shape.begin(), shape.end(), std::string(tag));
}

std::unique_ptr<RenderObject> build_page(Hummingbird::DOM::Node* body, const std::string& css,
                                         Hummingbird::Test::TestGraphicsContext& context) {
    Parser parser(css);
    Stylesheet sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body);
    TreeBuilder builder;
    auto root = builder.build(body);
    if (root) root->layout(context, Rect{0, 0, 400, 300});
    return root;
}
}  // namespace

// The full CSS 2.1 section 9.2.1.1 shape: `<a>before<div>x</div>after</a>` is
// THREE boxes, not one. Both `<a>` fragments keep the element's identity, so
// both carry its styling and both hit-test as the same link.
TEST(InlineLayoutTest, AnInlineIsSplitAroundABlockChild) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    auto link = DomFactory::create_element(arena, "a");
    link->append_child(DomFactory::create_text(arena, "before"));
    auto block = DomFactory::create_element(arena, "div");
    block->append_child(DomFactory::create_text(arena, "middle"));
    link->append_child(std::move(block));
    link->append_child(DomFactory::create_text(arena, "after"));
    p->append_child(std::move(link));
    body->append_child(std::move(p));

    Hummingbird::Test::TestGraphicsContext context;
    auto root = build_page(body.get(), "body, p, a { margin: 0; padding: 0; } div { display: block; }", context);
    ASSERT_NE(root, nullptr);

    std::vector<std::string> shape;
    collect_shape(root.get(), shape);
    EXPECT_EQ(count_tag(shape, "a"), 2) << "the inline was not split into a fragment either side of the block";
    EXPECT_EQ(count_tag(shape, "div"), 1) << "the block child was duplicated or lost";

    // The block is a SIBLING of the fragments, not nested inside one: it was
    // hoisted to the nearest block container.
    const RenderObject* para = root->get_children()[0].get();
    ASSERT_EQ(para->get_children().size(), 3u) << "the split sequence was not spliced into the block container";
}

// `<a><div>x</div></a>` with no text either side. The spec creates no boxes for
// empty fragments, so the answer is one block and nothing else. Emitting the
// flanking zero-width inlines would put boxes on the page that never existed —
// and the collapse invariant would report them, correctly.
TEST(InlineLayoutTest, AnInlineWithOnlyABlockChildLeavesNoEmptyFragments) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    auto link = DomFactory::create_element(arena, "a");
    auto block = DomFactory::create_element(arena, "div");
    block->append_child(DomFactory::create_text(arena, "only"));
    link->append_child(std::move(block));
    p->append_child(std::move(link));
    body->append_child(std::move(p));

    Hummingbird::Test::TestGraphicsContext context;
    auto root = build_page(body.get(), "body, p, a { margin: 0; padding: 0; } div { display: block; }", context);
    ASSERT_NE(root, nullptr);

    std::vector<std::string> shape;
    collect_shape(root.get(), shape);
    EXPECT_EQ(count_tag(shape, "a"), 0) << "an empty inline fragment was emitted around the block";
    EXPECT_EQ(count_tag(shape, "div"), 1);
}

// A block nested several inlines deep rises until it reaches a block container.
// Nothing special-cases depth: each inline parent receives the sequence its
// child produced and splits in turn.
TEST(InlineLayoutTest, ABlockRisesThroughNestedInlines) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    auto outer = DomFactory::create_element(arena, "a");
    auto inner = DomFactory::create_element(arena, "span");
    inner->append_child(DomFactory::create_text(arena, "x"));
    auto block = DomFactory::create_element(arena, "div");
    block->append_child(DomFactory::create_text(arena, "deep"));
    inner->append_child(std::move(block));
    outer->append_child(std::move(inner));
    p->append_child(std::move(outer));
    body->append_child(std::move(p));

    Hummingbird::Test::TestGraphicsContext context;
    auto root = build_page(body.get(), "body, p, a, span { margin: 0; padding: 0; } div { display: block; }", context);
    ASSERT_NE(root, nullptr);

    const RenderObject* para = root->get_children()[0].get();
    ASSERT_EQ(para->get_children().size(), 2u) << "the block did not rise to the block container";
    bool div_is_direct_child = false;
    for (const auto& child : para->get_children()) {
        if (const auto* element = dynamic_cast<const Element*>(child->get_dom_node())) {
            if (element->get_tag_name() == "div") div_is_direct_child = true;
        }
    }
    EXPECT_TRUE(div_is_direct_child) << "the block is still nested inside an inline";
}

// An out-of-flow child does NOT split its inline: it takes no part in the inline
// formatting context, so breaking a link in two around an absolutely positioned
// overlay would be wrong — and an `<a>` wrapping a positioned badge is a common
// card idiom, so this would have fired everywhere.
TEST(InlineLayoutTest, AnAbsolutelyPositionedChildDoesNotSplitAnInline) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    auto link = DomFactory::create_element(arena, "a");
    link->append_child(DomFactory::create_text(arena, "before"));
    auto badge = DomFactory::create_element(arena, "div");
    badge->set_attribute("id", "badge");
    link->append_child(std::move(badge));
    link->append_child(DomFactory::create_text(arena, "after"));
    p->append_child(std::move(link));
    body->append_child(std::move(p));

    Hummingbird::Test::TestGraphicsContext context;
    auto root =
        build_page(body.get(), "body, p, a { margin: 0; padding: 0; } #badge { position: absolute; top: 0; }", context);
    ASSERT_NE(root, nullptr);

    std::vector<std::string> shape;
    collect_shape(root.get(), shape);
    EXPECT_EQ(count_tag(shape, "a"), 1)
        << "an out-of-flow child split the inline; it does not participate in the line at all";
}

// An INLINE-BLOCK is not split. It establishes a block formatting context, so a
// block-level child is ordinary content that BlockBox already segments —
// splitting it would destroy the atomic box the line is supposed to contain.
TEST(InlineLayoutTest, AnInlineBlockIsNotSplitByItsBlockChildren) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    auto card = DomFactory::create_element(arena, "span");
    card->set_attribute("id", "card");
    auto block = DomFactory::create_element(arena, "div");
    block->append_child(DomFactory::create_text(arena, "inside"));
    card->append_child(std::move(block));
    p->append_child(std::move(card));
    body->append_child(std::move(p));

    Hummingbird::Test::TestGraphicsContext context;
    auto root = build_page(body.get(), "body, p { margin: 0; padding: 0; } #card { display: inline-block; }", context);
    ASSERT_NE(root, nullptr);

    std::vector<std::string> shape;
    collect_shape(root.get(), shape);
    EXPECT_EQ(count_tag(shape, "span"), 1) << "the inline-block was split; it should keep its block child";
    const RenderObject* para = root->get_children()[0].get();
    ASSERT_EQ(para->get_children().size(), 1u) << "the block child was hoisted out of an inline-block";
}

// A FLOATED child does not split its inline either. CSS 2.1 §9.2.1.1 breaks an
// inline around an "in-flow block-level box", and §9.5 takes a float out of the
// normal flow — so a float is exactly as ineligible as an absolute.
//
// The first version of the split checked `is_out_of_flow`, which is
// absolute-or-fixed, and the comment above it claimed "in-flow" while the code
// did not test for it. Found on seznam.cz through the inspector's new ancestor
// chain: `div.mol-rss-article-popover-opener-wrapper[block,static,70]` — a
// static block 70px wide inside a 252.985px <h3>. An in-flow static block fills
// its container, so a shrink-to-fit width with absolute and fixed both ruled
// out leaves only float.
TEST(InlineLayoutTest, AFloatedChildDoesNotSplitAnInline) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    auto link = DomFactory::create_element(arena, "a");
    link->append_child(DomFactory::create_text(arena, "before"));
    auto badge = DomFactory::create_element(arena, "div");
    badge->set_attribute("id", "badge");
    badge->append_child(DomFactory::create_text(arena, "x"));
    link->append_child(std::move(badge));
    link->append_child(DomFactory::create_text(arena, "after"));
    p->append_child(std::move(link));
    body->append_child(std::move(p));

    Hummingbird::Test::TestGraphicsContext context;
    auto root = build_page(body.get(), "body, p, a { margin: 0; padding: 0; } #badge { float: right; }", context);
    ASSERT_NE(root, nullptr);

    std::vector<std::string> shape;
    collect_shape(root.get(), shape);
    EXPECT_EQ(count_tag(shape, "a"), 1)
        << "a floated child split the inline; a float is out of normal flow, so the inline is not broken around it";
}

// --- T-CSS-INLINE-FLEX-1 ----------------------------------------------------
//
// `display: inline-flex` is an INLINE-LEVEL flex container. Getting it wrong is
// not a near miss, it is the opposite axis: an unimplemented value left the
// element at its tag default, so a <div> became `block`, and since the §9.2.1.1
// split a block inside an inline breaks the line around it.
//
// This is seznam.cz's headline, in shape. Every one of them carries an
// inline-flex badge wrapper inside a <span>, and every one of them grew ~18px.
TEST(InlineLayoutTest, AnInlineFlexChildDoesNotSplitAnInline) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    auto link = DomFactory::create_element(arena, "a");
    link->append_child(DomFactory::create_text(arena, "Headline text"));
    auto wrapper = DomFactory::create_element(arena, "div");
    wrapper->set_attribute("id", "badge");
    wrapper->append_child(DomFactory::create_text(arena, "S"));
    link->append_child(std::move(wrapper));
    // Text AFTER the badge as well. Without it the badge is the last child, the
    // trailing fragment is empty and never emitted, and the count is 1 whether
    // the inline split or not — the first version of this test asserted exactly
    // that and passed against the broken engine.
    link->append_child(DomFactory::create_text(arena, "tail"));
    p->append_child(std::move(link));
    body->append_child(std::move(p));

    Hummingbird::Test::TestGraphicsContext context;
    auto root =
        build_page(body.get(), "body, p, a { margin: 0; padding: 0; } #badge { display: inline-flex; }", context);
    ASSERT_NE(root, nullptr);

    std::vector<std::string> shape;
    collect_shape(root.get(), shape);
    EXPECT_EQ(count_tag(shape, "a"), 1)
        << "an inline-flex child split the inline; inline-flex is INLINE-level and belongs on the line";
}

// And it must sit ON the line, with text either side, rather than merely
// failing to split it. A box can avoid splitting by being ignored entirely,
// which would pass the test above and render nothing.
TEST(InlineLayoutTest, AnInlineFlexBoxSitsOnTheLineBetweenText) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    p->append_child(DomFactory::create_text(arena, "before"));
    auto badge = DomFactory::create_element(arena, "div");
    badge->set_attribute("id", "badge");
    badge->append_child(DomFactory::create_text(arena, "B"));
    p->append_child(std::move(badge));
    p->append_child(DomFactory::create_text(arena, "after"));
    body->append_child(std::move(p));

    Hummingbird::Test::TestGraphicsContext context;
    auto root = build_page(body.get(), "body, p { margin: 0; padding: 0; } #badge { display: inline-flex; }", context);
    ASSERT_NE(root, nullptr);

    const RenderObject* para = root->get_children()[0].get();
    ASSERT_EQ(para->get_children().size(), 3u);
    const auto& before = para->get_children()[0]->get_rect();
    const auto& badge_rect = para->get_children()[1]->get_rect();
    const auto& after = para->get_children()[2]->get_rect();

    EXPECT_GT(badge_rect.width, 0.0f) << "the inline-flex box laid out to nothing";
    EXPECT_GT(badge_rect.height, 0.0f);
    // One line: all three share a y, and each starts after the previous ends.
    EXPECT_FLOAT_EQ(badge_rect.y, before.y) << "the badge dropped to its own line";
    EXPECT_FLOAT_EQ(after.y, before.y) << "the text after the badge dropped to its own line";
    EXPECT_GE(badge_rect.x, before.x + before.width - 0.01f);
    EXPECT_GE(after.x, badge_rect.x + badge_rect.width - 0.01f);
}

// It is a FLEX container, not just an inline-block: its children lay out as
// flex items. A row of items sits side by side, which is the whole reason a
// page reaches for `inline-flex` rather than `inline-block`.
TEST(InlineLayoutTest, AnInlineFlexBoxLaysItsChildrenOutAsFlexItems) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    auto badge = DomFactory::create_element(arena, "div");
    badge->set_attribute("id", "badge");
    for (const char* label : {"one", "two"}) {
        auto item = DomFactory::create_element(arena, "span");
        item->set_attribute("class", "item");
        item->append_child(DomFactory::create_text(arena, label));
        badge->append_child(std::move(item));
    }
    p->append_child(std::move(badge));
    body->append_child(std::move(p));

    Hummingbird::Test::TestGraphicsContext context;
    auto root = build_page(body.get(),
                           "body, p { margin: 0; padding: 0; } #badge { display: inline-flex; } .item { display: "
                           "block; }",
                           context);
    ASSERT_NE(root, nullptr);

    const RenderObject* para = root->get_children()[0].get();
    ASSERT_EQ(para->get_children().size(), 1u);
    const RenderObject* flex = para->get_children()[0].get();
    ASSERT_EQ(flex->get_children().size(), 2u);
    const auto& first = flex->get_children()[0]->get_rect();
    const auto& second = flex->get_children()[1]->get_rect();
    // Two BLOCK children would stack. As flex items in a row they sit side by
    // side — that difference is what makes this a flex container.
    EXPECT_GT(second.x, first.x) << "the children stacked; this is not a flex container";
    EXPECT_FLOAT_EQ(second.y, first.y);
}

// `white-space: nowrap` on an INLINE prevents its own content being split
// across lines. The engine read `white-space` from the BLOCK only, so a nowrap
// span's children were broken apart like any others.
//
// seznam.cz's headline badge is `<span class="white-space-no-wrap">&nbsp;<div
// class="wrapper"><button>…</button></div></span>`. The nbsp stayed on the
// headline's last line and the badge dropped to a line of its own — measured
// 2026-08-22 as a span 37px tall (two lines) with its button 19px below its
// own top. The badge has `opacity: 0`, so what the reader sees is a blank line
// under some headlines and not others, depending on how the title happened to
// wrap.
TEST(InlineLayoutTest, NowrapOnAnInlineKeepsItsContentOnOneLine) {
    Hummingbird::Core::ArenaAllocator arena(1 << 15);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    p->append_child(DomFactory::create_text(arena, "Some headline text that fills the line"));
    auto keep = DomFactory::create_element(arena, "span");
    keep->set_attribute("id", "keep");
    keep->append_child(DomFactory::create_text(arena, "x"));
    auto badge = DomFactory::create_element(arena, "span");
    badge->set_attribute("id", "badge");
    badge->append_child(DomFactory::create_text(arena, "Summary"));
    keep->append_child(std::move(badge));
    p->append_child(std::move(keep));
    body->append_child(std::move(p));

    Hummingbird::Test::TestGraphicsContext context;
    auto root = build_page(body.get(),
                           "body, p, span { margin: 0; padding: 0; } "
                           "p { width: 120px; } #keep { white-space: nowrap; } #badge { display: inline-flex; }",
                           context);
    ASSERT_NE(root, nullptr);

    const RenderObject* keep_box = nullptr;
    std::function<void(const RenderObject*)> visit = [&](const RenderObject* n) {
        if (!n || keep_box) return;
        if (const auto* e = dynamic_cast<const Element*>(n->get_dom_node())) {
            if (const auto* id = e->find_attribute("id")) {
                if (*id == "keep") {
                    keep_box = n;
                    return;
                }
            }
        }
        for (const auto& c : n->get_children()) visit(c.get());
    };
    visit(root.get());
    ASSERT_NE(keep_box, nullptr);

    // One line: the nowrap span's own box is a single line tall. Two lines means
    // it was broken between the "x" and the badge, which is what nowrap forbids.
    EXPECT_LT(keep_box->get_rect().height, 30.0f)
        << "the nowrap span spans " << keep_box->get_rect().height << "px — its content was split across lines";
}

// An OUT-OF-FLOW child does not contribute to its inline parent's box.
//
// A GUARD, not a fix, and the distinction is recorded because it was nearly
// mistaken for one. super.cz's inspector chain shows
// `a.c_V[inline,static,1024]` — a link 1024px wide inside a 187px div, exactly
// the width of the full-screen fixed image inside it. `finalize_inline_layout`
// unions its children's rects and skips `position: absolute` but not
// `position: fixed`, which looks like an obvious cause.
//
// It is not reproduced here. This test was written twice — once with a single
// layout pass, once with positioning and a second pass, which is what a real
// page does — and PASSES both ways. So the code's asymmetry is real but is not
// what inflated that link, and changing it would have been a fix with no
// failing test behind it. Filed as an open observation instead
// (T-LAYOUT-INLINE-FIXED-CHILD-WIDTH-1); this pins the property meanwhile.
TEST(InlineLayoutTest, AFixedChildDoesNotInflateItsInlineParent) {
    Hummingbird::Core::ArenaAllocator arena(1 << 15);
    auto body = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    auto link = DomFactory::create_element(arena, "a");
    link->set_attribute("id", "link");
    link->append_child(DomFactory::create_text(arena, "hi"));
    auto overlay = DomFactory::create_element(arena, "span");
    overlay->set_attribute("id", "overlay");
    link->append_child(std::move(overlay));
    p->append_child(std::move(link));
    body->append_child(std::move(p));

    Hummingbird::Test::TestGraphicsContext context;
    auto root = build_page(body.get(),
                           "body, p, a, span { margin: 0; padding: 0; } "
                           "#overlay { position: fixed; top: 0; left: 0; width: 500px; height: 300px; }",
                           context);
    ASSERT_NE(root, nullptr);

    // TWO passes with positioning between them, which is what a real page does
    // dozens of times per load. Positioning is what gives the fixed box its
    // viewport-sized rect; the NEXT layout is where the union picks it up. One
    // pass alone does not reproduce this, and the first version of this test
    // did exactly one and passed against the bug.
    const Rect viewport{0, 0, 200, 200};
    Positioning::apply_positioning(*root, context, viewport);
    root->layout(context, viewport);
    Positioning::apply_positioning(*root, context, viewport);

    const RenderObject* link_box = nullptr;
    std::function<void(const RenderObject*)> visit = [&](const RenderObject* n) {
        if (!n || link_box) return;
        if (const auto* e = dynamic_cast<const Element*>(n->get_dom_node())) {
            if (const auto* id = e->find_attribute("id")) {
                if (*id == "link") {
                    link_box = n;
                    return;
                }
            }
        }
        for (const auto& c : n->get_children()) visit(c.get());
    };
    visit(root.get());
    ASSERT_NE(link_box, nullptr);

    EXPECT_LT(link_box->get_rect().width, 100.0f)
        << "the link is " << link_box->get_rect().width << "px wide — it absorbed its fixed child's 500px box";
}

namespace {

// A page parsed, styled and laid out the way the pipeline does it, 600px wide.
struct SvgPage {
    Hummingbird::Core::ArenaAllocator arena{1 << 16};
    Hummingbird::Core::ArenaPtr<Node> dom;
    std::unique_ptr<RenderObject> root;
    Hummingbird::Test::TestGraphicsContext context;

    SvgPage(std::string_view html, const std::string& css) {
        dom = std::move(Hummingbird::Html::Parser(arena, html).parse().dom);
        Parser parser("body{margin:0}" + css);
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, dom.get());
        root = TreeBuilder().build(dom.get());
        const Rect viewport{0, 0, 600, 400};
        root->layout(context, {viewport, SizeConstraint::Definite, viewport.width});
        Positioning::apply_positioning(*root, context, viewport);
    }

    static const RenderObject* find(const RenderObject* node, std::string_view attribute, std::string_view value) {
        if (!node) return nullptr;
        if (const auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
            if (const auto* found = element->find_attribute(attribute)) {
                const std::string padded = " " + *found + " ";
                if (padded.find(" " + std::string(value) + " ") != std::string::npos) return node;
            }
        }
        for (const auto& child : node->get_children()) {
            if (const auto* found = find(child.get(), attribute, value)) return found;
        }
        return nullptr;
    }

    Rect rect_of(std::string_view id) const {
        const auto* box = find(root.get(), "id", id);
        EXPECT_NE(box, nullptr) << id;
        return box ? box->get_rect() : Rect{};
    }
    const RenderObject* by_class(std::string_view name) const {
        const auto* box = find(root.get(), "class", name);
        EXPECT_NE(box, nullptr) << name;
        return box;
    }
};

}  // namespace

// The reported case (T-LAYOUT-SVG-VIEWBOX-RATIO-1): the hamburger button in the
// header of novinky.cz and seznamzpravy.cz. Markup verbatim from the served
// page; rules verbatim from its inline stylesheet (the ones that reach these
// four elements). `HB_DEBUG_LAYOUT_DUMP=ribbon-button` printed on the live page:
//   <button> rect=(0,0 32x32) display=flex width=16px height=16px
//            box-sizing=content-box pad=(8,8,8,8) justify=center align-items=center
//     <svg> class='ribbon-icon ribbon-icon__menu' rect=(16,10 0x12) display=block
//           width=auto height=12px
//       <path> rect=(0,0 0x0) display=inline
// and `HB_DEBUG_FLEX=ribbon-button__button`:
//   <svg> basis_from=max-content-probe base=0 ... final=0
// The icon is a flex item, so it is blockified, and a block-level box was
// measured from its children: the `<path>`. Chrome (150, the same markup and
// rules): svg 14x12 at (9,10) in the button.
TEST(SvgSizingTest, TheNovinkyHamburgerIconGetsItsWidthFromItsViewBox) {
    SvgPage page(
        "<div class=\"ribbon__start\"><div class=\"ribbon-button ribbon__menu-button\"><button type=\"button\" "
        "role=\"navigation\" aria-label=\"Otev\xC5\x99\xC3\xADt hlavn\xC3\xAD menu\" data-dot=\"lista_hamburger\" "
        "class=\"ribbon-button__button\"><svg version=\"1.1\" viewBox=\"0 0 14 12\" aria-label=\"Menu\" "
        "xmlns=\"http://www.w3.org/2000/svg\" class=\"ribbon-icon ribbon-icon__menu\"><path fill=\"currentColor\" "
        "fill-rule=\"evenodd\" d=\"M1 12h12a1 1 0 100-2H1a1 1 0 100 2m0-5h12a1 1 0 100-2H1a1 1 0 100 2m0-7h12a1 1 0 "
        "110 2H1a1 1 0 110-2\"></path></svg></button></div></div>",
        ".ribbon-button{display:flex;position:relative;flex-shrink:0;align-items:center;text-decoration:none}"
        ".ribbon-button__button{display:flex;box-sizing:border-box;margin:0;border:0;padding:0;width:100%;"
        "height:100%;overflow:visible;justify-content:center;align-items:center;font-family:inherit;"
        "font-size:100%;line-height:100%;text-align:center;color:inherit;text-transform:none;"
        "background:transparent;cursor:pointer;outline:none}"
        ".ribbon__menu-button{margin-right:8px;margin-left:-8px;color:#909090}"
        ".ribbon__menu-button .ribbon-button__button{box-sizing:content-box;border-radius:4px;padding:8px;"
        "width:16px;height:16px}"
        ".ribbon__start,.ribbon__center,.ribbon__end{display:flex;align-items:center}"
        ".ribbon__menu-button .ribbon-icon{height:12px}");

    const RenderObject* button = page.by_class("ribbon-button__button");
    const RenderObject* icon = page.by_class("ribbon-icon__menu");
    ASSERT_NE(button, nullptr);
    ASSERT_NE(icon, nullptr);
    EXPECT_FLOAT_EQ(button->get_rect().width, 32.0f);
    EXPECT_FLOAT_EQ(button->get_rect().height, 32.0f);
    EXPECT_FLOAT_EQ(icon->get_rect().width, 14.0f) << "12px high, viewBox 14:12";
    EXPECT_FLOAT_EQ(icon->get_rect().height, 12.0f);
    EXPECT_FLOAT_EQ(icon->get_rect().x, 9.0f) << "centred in the 16px content box behind 8px of padding";
    EXPECT_FLOAT_EQ(icon->get_rect().y, 10.0f);
    EXPECT_TRUE(icon->get_children().empty()) << "the <path> is the picture, not a CSS box";
}

// Every size below is what Chrome 150 gives the same markup in a 600px body
// (printed with getBoundingClientRect; 514.29 is 600 * 12 / 14).
TEST(SvgSizingTest, ASizeComesFromTheViewBoxRatioWhereverOneDimensionIsMissing) {
    SvgPage page(
        "<div><svg id=\"height-css\" viewBox=\"0 0 14 12\" style=\"height:12px\"></svg></div>"
        "<div><svg id=\"width-css\" viewBox=\"0 0 14 12\" style=\"width:28px\"></svg></div>"
        "<div><svg id=\"height-attr\" height=\"12\" viewBox=\"0 0 14 12\"></svg></div>"
        "<div><svg id=\"width-attr\" width=\"28\" viewBox=\"0 0 14 12\"></svg></div>"
        "<div><svg id=\"both-css\" viewBox=\"0 0 14 12\" style=\"width:28px;height:28px\"></svg></div>"
        "<div><svg id=\"attrs-and-css\" width=\"48\" height=\"24\" viewBox=\"0 0 14 12\" style=\"height:12px\">"
        "</svg></div>"
        "<div><svg id=\"commas\" viewBox=\"0,0,14,12\" style=\"height:12px\"></svg></div>"
        "<div><svg id=\"no-viewbox\" style=\"height:12px\"></svg></div>"
        "<div><svg id=\"bad-viewbox\" viewBox=\"0 0 0 12\" style=\"height:12px\"></svg></div>"
        "<div style=\"display:flex;align-items:center\"><svg id=\"flex-item\" viewBox=\"0 0 14 12\" "
        "style=\"height:12px\"></svg></div>",
        "");
    const auto expect_size = [&](std::string_view id, float width, float height) {
        const Rect rect = page.rect_of(id);
        EXPECT_NEAR(rect.width, width, 0.01f) << id;
        EXPECT_NEAR(rect.height, height, 0.01f) << id;
    };
    expect_size("height-css", 14.0f, 12.0f);
    expect_size("width-css", 28.0f, 24.0f);
    expect_size("height-attr", 14.0f, 12.0f);
    expect_size("width-attr", 28.0f, 24.0f);
    expect_size("both-css", 28.0f, 28.0f);
    // The attributes are dimensions; CSS overrides the one it names.
    expect_size("attrs-and-css", 48.0f, 12.0f);
    expect_size("commas", 14.0f, 12.0f);
    // No ratio: the 300px default stands beside the specified height.
    expect_size("no-viewbox", 300.0f, 12.0f);
    expect_size("bad-viewbox", 300.0f, 12.0f);
    expect_size("flex-item", 14.0f, 12.0f);
}

// Neither dimension given. Without a viewBox that is the 300x150 default.
// With one the element has a shape and no size, and takes the width a block
// would: Chrome 150 lays `<svg viewBox="0 0 14 12">` out 600 x 514.29 in a
// 600px block, inline or `display: block`, and 70 x 60 under `max-width: 70px`.
TEST(SvgSizingTest, WithNoDimensionsAViewBoxFillsTheContainingBlockAndNoViewBoxIsTheDefault) {
    SvgPage page(
        "<div><svg id=\"plain\"></svg></div>"
        "<div><svg id=\"inline\" viewBox=\"0 0 14 12\"></svg></div>"
        "<div><svg id=\"block\" viewBox=\"0 0 14 12\" style=\"display:block\"></svg></div>"
        "<div><svg id=\"capped\" viewBox=\"0 0 14 12\" style=\"max-width:70px\"></svg></div>"
        "<div style=\"width:200px;padding:0 10px\"><svg id=\"narrow\" viewBox=\"0 0 14 12\" "
        "style=\"display:block;margin:0 15px\"></svg></div>"
        "<div style=\"display:flex;flex-direction:column\"><svg id=\"column-item\" viewBox=\"0 0 14 12\"></svg></div>",
        "");
    const auto expect_size = [&](std::string_view id, float width, float height) {
        const Rect rect = page.rect_of(id);
        EXPECT_NEAR(rect.width, width, 0.01f) << id;
        EXPECT_NEAR(rect.height, height, 0.01f) << id;
    };
    expect_size("plain", 300.0f, 150.0f);
    expect_size("inline", 600.0f, 600.0f * 12.0f / 14.0f);
    expect_size("block", 600.0f, 600.0f * 12.0f / 14.0f);
    expect_size("capped", 70.0f, 60.0f);
    expect_size("narrow", 170.0f, 170.0f * 12.0f / 14.0f);
    expect_size("column-item", 600.0f, 600.0f * 12.0f / 14.0f);
    EXPECT_LAYOUT_INVARIANTS(*page.root, (Rect{0, 0, 600, 400}));
}

// The same rule for the other replaced element. A flex item is blockified,
// and a block-level box with no authored width was measured from its children;
// an `<img>` has none, so its base size was 0 and the next item started on top
// of it. Pinned: the item after the picture starts where the picture ends.
TEST(SvgSizingTest, ABlockLevelImageIsMeasuredAsItselfInAFlexRow) {
    SvgPage page(
        "<div style=\"display:flex\"><img id=\"picture\" width=\"40\" height=\"20\" style=\"width:auto;height:20px\">"
        "<span id=\"after\">x</span></div>"
        "<div style=\"display:flex\"><svg id=\"icon\" viewBox=\"0 0 14 12\" style=\"height:12px\"><path d=\"M0 0h14\">"
        "</path></svg><span id=\"after-icon\">x</span></div>",
        "");
    const Rect picture = page.rect_of("picture");
    EXPECT_FLOAT_EQ(picture.width, 40.0f) << "20px high, 40:20 from its attributes";
    EXPECT_FLOAT_EQ(page.rect_of("after").x, picture.x + picture.width);
    const Rect icon = page.rect_of("icon");
    EXPECT_FLOAT_EQ(icon.width, 14.0f);
    EXPECT_FLOAT_EQ(page.rect_of("after-icon").x, icon.x + icon.width);
}
