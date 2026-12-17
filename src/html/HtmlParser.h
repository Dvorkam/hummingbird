#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "core/dom/Text.h"
#include "core/utils/WarnOnce.h"
#include "html/HtmlTokenizer.h"

namespace Hummingbird {
namespace DOM {
class Element;
}  // namespace DOM
namespace Html {
struct CharacterDataToken;
struct EndTagToken;
struct StartTagToken;
}  // namespace Html
}  // namespace Hummingbird

namespace Hummingbird::Html {

class Parser {
public:
    // The HTML spec has two entry points, and they differ in exactly this:
    // parsing a DOCUMENT synthesizes the html/head/body skeleton, parsing a
    // FRAGMENT (innerHTML) must not — the caller is inserting the result into an
    // existing tree and a second <body> in the middle of it would be nonsense.
    enum class Mode { Document, Fragment };
    Parser(Core::ArenaAllocator& arena, std::string_view html, Mode mode = Mode::Document);

    // The source is borrowed, not copied: `Tokenizer` holds a `string_view` over
    // it and reads it during `parse()`, which happens after this constructor
    // returns. A temporary `std::string` argument is therefore always a bug —
    // it is destroyed at the end of the constructor call and `parse()` reads
    // freed memory.
    //
    // Deleting the rvalue overload turns that into a compile error. It is here
    // because the mistake was made and shipped: a test built its HTML as
    // `"<html><body>" + body + "</body></html>"` inline, and the result was a
    // suite that passed three runs in a row and then reported a box at 700px
    // instead of 400px. Undefined behaviour that usually works is the expensive
    // kind, and the correct spelling (a named local) is one line away.
    //
    // Note this is NOT a hazard the CSS parser shares: `Css::Parser` copies its
    // input into a member and tokenizes in its constructor, so a temporary is
    // fine there. Only this one borrows and defers.
    Parser(Core::ArenaAllocator&, std::string&&, Mode = Mode::Document) = delete;

    // A string literal is safe — static storage outlives any parse — but
    // `const char*` converts equally well to `string_view` and to `string`, so
    // without this the deleted overload above would make every literal call
    // site ambiguous. Exact match on the pointer, so this wins for literals and
    // changes nothing else.
    Parser(Core::ArenaAllocator& arena, const char* html, Mode mode = Mode::Document)
        : Parser(arena, std::string_view(html), mode) {}
    struct Result {
        Core::ArenaPtr<DOM::Node> dom;
        std::vector<std::string> style_blocks;
        std::vector<std::string> stylesheet_links;
        std::vector<std::string> image_links;
        std::unordered_set<std::string> unsupported_tags;
    };

    Result parse();

private:
    struct ParseState {
        std::vector<DOM::Node*> open_elements;
        // Start tags omitted at the depth limit. Their matching end tags must
        // not pop an accepted ancestor from open_elements.
        std::vector<std::string> ignored_elements;
        bool in_style = false;
        // Whether the currently open <textarea> has already absorbed a chunk of
        // content, so only the first one drops the spec's leading newline.
        bool textarea_has_value = false;

        // The implied skeleton (T-HTML-TREE-SKELETON-1). These always exist, so
        // they are pointers rather than optionals: the question is never
        // "is there a body" but "where does this tag belong".
        DOM::Element* html_element = nullptr;
        DOM::Element* head_element = nullptr;
        DOM::Element* body_element = nullptr;
        // True until the first thing that can only belong in the body. Stands in
        // for the spec's before-head/in-head/after-head insertion modes, which
        // are a bigger machine than this parser has; see build_skeleton.
        bool in_head_phase = true;
    };

    void handle_start_tag(const StartTagToken& tag_data, ParseState& state);
    void handle_end_tag(const EndTagToken& end_data, ParseState& state);
    void handle_character_data(const CharacterDataToken& char_data, ParseState& state);

    DOM::Node* select_parent(const ParseState& state, std::string_view tag_name) const;
    // Creates the html/head/body elements the HTML spec guarantees every
    // document has, whether or not the author wrote the tags.
    void build_skeleton(DOM::Node* root, ParseState& state);
    Mode m_mode = Mode::Document;
    // Handles <html>/<head>/<body> start tags, which must MERGE into the
    // skeleton rather than create a second copy. Returns true when consumed.
    bool handle_skeleton_start_tag(const StartTagToken& tag_data, std::string_view lowered_name, ParseState& state);
    void apply_attributes(DOM::Element& element, const StartTagToken& tag_data);
    void append_text_node(DOM::Node* parent, std::string_view text);
    void track_unsupported_tag(std::string_view tag_name);
    void track_semantic_tag(std::string_view tag_name);
    void maybe_close_paragraph(ParseState& state, std::string_view tag_name);
    void pop_to_matching_ancestor(ParseState& state, std::string_view tag_name);
    void maybe_close_list_item(ParseState& state, std::string_view tag_name);
    void maybe_close_option(ParseState& state, std::string_view tag_name);
    void warn_depth_limit();

    Tokenizer m_tokenizer;
    Core::ArenaAllocator& m_arena;
    Core::Utils::WarnOnce m_unsupported_tags;
    std::unordered_set<std::string> m_semantic_tags;
    std::vector<std::string> m_style_blocks;
    std::vector<std::string> m_stylesheet_links;
    std::vector<std::string> m_image_links;
    bool m_failed = false;
    bool m_warned_depth_limit = false;
};

}  // namespace Hummingbird::Html
