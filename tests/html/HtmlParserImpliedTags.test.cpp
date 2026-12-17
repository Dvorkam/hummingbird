// T-HTML-IMPLIED-BODY-1: <html>, <head> and <body> may all be omitted, and
// tree construction must still put head content in head and everything else
// in body. A page written `<!doctype html><meta charset><style>…</style><p>…`
// rendered blank: once a head-only tag had moved the insertion point into
// <head>, the next ordinary start tag did not leave it, so every <p> was built
// inside the display:none head (found by Albers, 13 elements and 3 boxes).
//
// The cases are the WHATWG "in head" / "after head" rules ("anything else":
// pop the head, insert the implied body, reprocess), written in the html5lib
// tree-construction test format so each expectation can be checked against
// the spec and against any browser's DOM by eye. Text is shown with "\n" for a
// newline; attributes are listed sorted, one per line, as html5lib does.

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "core/dom/Text.h"
#include "html/HtmlParser.h"

namespace {

void print_node(const Hummingbird::DOM::Node* node, int depth, std::string& out) {
    const std::string indent = "| " + std::string(static_cast<size_t>(depth) * 2, ' ');
    if (const auto* text = dynamic_cast<const Hummingbird::DOM::Text*>(node)) {
        out += indent + "\"";
        for (char c : text->get_text()) {
            if (c == '\n') {
                out += "\\n";
            } else {
                out += c;
            }
        }
        out += "\"\n";
        return;
    }
    const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node);
    if (!element) return;
    out += indent + "<" + element->get_tag_name() + ">\n";
    std::vector<std::pair<std::string, std::string>> attributes;
    for (const auto& [name, value] : element->get_attributes()) attributes.emplace_back(name, value);
    std::sort(attributes.begin(), attributes.end());
    for (const auto& [name, value] : attributes) {
        out += "| " + std::string(static_cast<size_t>(depth + 1) * 2, ' ') + name + "=\"" + value + "\"\n";
    }
    for (const auto& child : node->get_children()) print_node(child.get(), depth + 1, out);
}

// The parsed document in html5lib's tree format, without the parser's own
// synthetic root wrapper.
std::string tree_of(std::string_view html) {
    Hummingbird::Core::ArenaAllocator arena(1 << 16);
    Hummingbird::Html::Parser parser(arena, html);
    auto result = parser.parse();
    std::string out;
    if (!result.dom) return "<parse failed>";
    for (const auto& child : result.dom->get_children()) print_node(child.get(), 0, out);
    return out;
}

struct Case {
    const char* data;
    const char* document;
};

// The omitted-tag cases. The first two are html5lib tests1.dat #1 and #2
// verbatim; the rest are the "in head" start tags (meta, title, base, link)
// followed by the different kinds of "anything else".
const Case kCases[] = {
    {"Test",
     "| <html>\n"
     "|   <head>\n"
     "|   <body>\n"
     "|     \"Test\"\n"},
    {"<p>One<p>Two",
     "| <html>\n"
     "|   <head>\n"
     "|   <body>\n"
     "|     <p>\n"
     "|       \"One\"\n"
     "|     <p>\n"
     "|       \"Two\"\n"},
    {"<meta charset=\"utf-8\"><p>x</p>",
     "| <html>\n"
     "|   <head>\n"
     "|     <meta>\n"
     "|       charset=\"utf-8\"\n"
     "|   <body>\n"
     "|     <p>\n"
     "|       \"x\"\n"},
    {"<!doctype html><meta charset=\"utf-8\"><p>x",
     "| <html>\n"
     "|   <head>\n"
     "|     <meta>\n"
     "|       charset=\"utf-8\"\n"
     "|   <body>\n"
     "|     <p>\n"
     "|       \"x\"\n"},
    {"<title>t</title><p>x",
     "| <html>\n"
     "|   <head>\n"
     "|     <title>\n"
     "|       \"t\"\n"
     "|   <body>\n"
     "|     <p>\n"
     "|       \"x\"\n"},
    {"<base href=\"/\"><link href=\"a.css\" rel=\"stylesheet\"><span>x</span>",
     "| <html>\n"
     "|   <head>\n"
     "|     <base>\n"
     "|       href=\"/\"\n"
     "|     <link>\n"
     "|       href=\"a.css\"\n"
     "|       rel=\"stylesheet\"\n"
     "|   <body>\n"
     "|     <span>\n"
     "|       \"x\"\n"},
    // An inline element and a void element are "anything else" too.
    {"<meta name=\"a\"><b>x</b>",
     "| <html>\n"
     "|   <head>\n"
     "|     <meta>\n"
     "|       name=\"a\"\n"
     "|   <body>\n"
     "|     <b>\n"
     "|       \"x\"\n"},
    {"<meta name=\"a\"><img src=\"i.png\">",
     "| <html>\n"
     "|   <head>\n"
     "|     <meta>\n"
     "|       name=\"a\"\n"
     "|   <body>\n"
     "|     <img>\n"
     "|       src=\"i.png\"\n"},
    // Whitespace after head content is inserted in the head ("in head":
    // character tokens that are whitespace); the next start tag still moves on.
    {"<meta name=\"a\">\n<p>x",
     "| <html>\n"
     "|   <head>\n"
     "|     <meta>\n"
     "|       name=\"a\"\n"
     "|     \"\\n\"\n"
     "|   <body>\n"
     "|     <p>\n"
     "|       \"x\"\n"},
    // An explicit <head> with no </head>: the same rule.
    {"<html><head><title>t</title><div>x</div>",
     "| <html>\n"
     "|   <head>\n"
     "|     <title>\n"
     "|       \"t\"\n"
     "|   <body>\n"
     "|     <div>\n"
     "|       \"x\"\n"},
    {"<html><head><p>x",
     "| <html>\n"
     "|   <head>\n"
     "|   <body>\n"
     "|     <p>\n"
     "|       \"x\"\n"},
    // A stray end tag in head is ignored ("in head": any other end tag) and
    // does not end the head; the start tag after it does.
    {"<meta name=\"a\"></p><p>x",
     "| <html>\n"
     "|   <head>\n"
     "|     <meta>\n"
     "|       name=\"a\"\n"
     "|   <body>\n"
     "|     <p>\n"
     "|       \"x\"\n"},
    // <script> and <style> are "in head" start tags too, with or without a
    // <meta> before them. (A <style>'s text goes to the parser's style blocks,
    // not into the DOM, so the case uses an empty one.)
    {"<script>var a;</script><p>x",
     "| <html>\n"
     "|   <head>\n"
     "|     <script>\n"
     "|       \"var a;\"\n"
     "|   <body>\n"
     "|     <p>\n"
     "|       \"x\"\n"},
    {"<style></style><meta name=\"a\"><p>x",
     "| <html>\n"
     "|   <head>\n"
     "|     <style>\n"
     "|     <meta>\n"
     "|       name=\"a\"\n"
     "|   <body>\n"
     "|     <p>\n"
     "|       \"x\"\n"},
    {"<p>x</p><script>var a;</script>",
     "| <html>\n"
     "|   <head>\n"
     "|   <body>\n"
     "|     <p>\n"
     "|       \"x\"\n"
     "|     <script>\n"
     "|       \"var a;\"\n"},
    // Unchanged: once in the body, a <meta> stays where it is written ("in
    // body" processes it with the "in head" rules at the current node).
    {"<p>x</p><meta name=\"a\">",
     "| <html>\n"
     "|   <head>\n"
     "|   <body>\n"
     "|     <p>\n"
     "|       \"x\"\n"
     "|     <meta>\n"
     "|       name=\"a\"\n"},
};

std::string read_fixture(const std::string& name) {
    std::ifstream file(std::string(HB_TEST_FIXTURE_DIR) + "/" + name, std::ios::binary);
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

std::vector<std::string> child_tags(const Hummingbird::DOM::Node* node) {
    std::vector<std::string> tags;
    for (const auto& child : node->get_children()) {
        if (const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(child.get())) {
            tags.push_back(element->get_tag_name());
        }
    }
    return tags;
}

}  // namespace

TEST(HtmlImpliedTagsTest, OmittedHtmlHeadAndBodyAreImpliedLikeTheSpec) {
    for (const auto& c : kCases) {
        EXPECT_EQ(tree_of(c.data), c.document) << "#data\n" << c.data;
    }
}

// The reported page, verbatim (tests/fixtures/html/implied_body_cap.html, from
// Albers's capture): head holds exactly the <meta> and the <style>, body holds
// the six paragraphs.
TEST(HtmlImpliedTagsTest, TheReportedPageKeepsItsParagraphsInTheBody) {
    const std::string html = read_fixture("html/implied_body_cap.html");
    ASSERT_FALSE(html.empty()) << "fixture missing";
    Hummingbird::Core::ArenaAllocator arena(1 << 16);
    Hummingbird::Html::Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    ASSERT_EQ(result.dom->get_children().size(), 1u);
    const auto* html_element = result.dom->get_children()[0].get();
    ASSERT_EQ(child_tags(html_element), (std::vector<std::string>{"head", "body"}));
    const auto* head = html_element->get_children()[0].get();
    const auto* body = html_element->get_children()[1].get();
    EXPECT_EQ(child_tags(head), (std::vector<std::string>{"meta", "style"})) << tree_of(html);
    EXPECT_EQ(child_tags(body), std::vector<std::string>(6, "p")) << tree_of(html);
    EXPECT_EQ(result.style_blocks.size(), 1u);
}
