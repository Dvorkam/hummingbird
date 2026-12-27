#include "html/HtmlTokenizer.h"

#include <utility>
#include <variant>

#include "html/HtmlStringUtils.h"
#include "html/HtmlTagMetadata.h"

namespace Hummingbird::Html {

Tokenizer::Tokenizer(std::string_view input) : m_input(input) {}

char Tokenizer::peek_char(size_t offset) const {
    if (m_pos + offset >= m_input.length()) {
        return '\0';
    }
    return m_input[m_pos + offset];
}

char Tokenizer::consume_char() {
    if (m_pos >= m_input.length()) return '\0';
    return m_input[m_pos++];
}

bool Tokenizer::eof() const {
    return m_pos >= m_input.length();
}

void Tokenizer::skip_whitespace() {
    while (!eof() && Utils::is_html_whitespace(peek_char())) {
        consume_char();
    }
}

void Tokenizer::parse_tag_name(std::string_view& out_name) {
    size_t start = m_pos;
    while (!eof() && Utils::is_tag_name_char(peek_char())) {
        consume_char();
    }
    out_name = m_input.substr(start, m_pos - start);
}

void Tokenizer::parse_attributes(std::vector<Attribute>& attrs) {
    while (!eof()) {
        skip_whitespace();
        if (peek_char() == '/' || peek_char() == '>') {
            break;
        }
        size_t name_start = m_pos;
        while (!eof() && Utils::is_attr_name_char(peek_char())) {
            consume_char();
        }
        std::string_view name = m_input.substr(name_start, m_pos - name_start);
        if (name.empty()) {
            consume_char();
            continue;
        }
        skip_whitespace();
        std::string_view value;
        if (peek_char() == '=') {
            consume_char();
            skip_whitespace();
            char quote = '\0';
            if (peek_char() == '"' || peek_char() == '\'') {
                quote = consume_char();
            }
            size_t val_start = m_pos;
            while (!eof() && ((quote && peek_char() != quote) ||
                              (!quote && !Utils::is_html_whitespace(peek_char()) && peek_char() != '>'))) {
                consume_char();
            }
            value = m_input.substr(val_start, m_pos - val_start);
            if (quote && peek_char() == quote) consume_char();
        }
        attrs.emplace_back(Attribute{name, value});
    }
}

Token Tokenizer::emit_tag(bool is_end_tag, bool self_closing, std::string_view tag_name, std::vector<Attribute> attrs) {
    if (is_end_tag) {
        return Token{TokenType::EndTag, EndTagToken{tag_name}};
    }
    StartTagToken start;
    start.name = tag_name;
    start.attributes = std::move(attrs);
    start.self_closing = self_closing;
    return Token{TokenType::StartTag, start};
}

Token Tokenizer::emit_less_than_as_text() const {
    // Called in the tag-open state, after handle_data_state consumed the '<'.
    return Token{TokenType::CharacterData, CharacterDataToken{m_input.substr(m_pos - 1, 1)}};
}

Token Tokenizer::emit_character_data() {
    size_t start = m_pos;
    while (!eof() && peek_char() != '<') {
        consume_char();
    }
    return Token{TokenType::CharacterData, CharacterDataToken{m_input.substr(start, m_pos - start)}};
}

bool Tokenizer::handle_data_state(Token& out) {
    if (peek_char() == '<') {
        consume_char();
        if (peek_char() == '/') {
            consume_char();
            m_state = State::EndTagOpen;
        } else {
            m_state = State::TagOpen;
        }
        return false;
    }
    out = emit_character_data();
    return true;
}

bool Tokenizer::handle_tag_open_state(Token& out) {
    if (peek_char() == '!') {
        skip_directive_or_comment();
        m_state = State::Data;
        return false;
    }
    if (peek_char() == '?') {
        skip_until('>');
        m_state = State::Data;
        return false;
    }
    // Only an ASCII letter starts a tag name (spec "tag open state"). Anything
    // else emits the '<' as text and reconsumes in the data state. This used to
    // accept any alphanumeric and, failing that, swallow everything up to the
    // next '>' as text: `1<2` opened an element named "2", and `x < y <b>z</b>`
    // printed "<b>" literally and lost the bold.
    if (!Utils::is_ascii_alpha(peek_char())) {
        m_state = State::Data;
        out = emit_less_than_as_text();
        return true;
    }
    std::string_view tag_name;
    parse_tag_name(tag_name);
    std::vector<Attribute> attrs;
    attrs.reserve(8);
    parse_attributes(attrs);
    bool self_closing = false;
    skip_whitespace();
    if (peek_char() == '/') {
        self_closing = true;
        consume_char();
    }
    if (peek_char() == '>') consume_char();
    // Script/style bodies (raw text) and textarea content (escapable raw text)
    // are consumed literally: switch modes so a '<' inside them — a JS string
    // literal, or a user-typed comment — is not tokenized as markup.
    if (!self_closing && TagMetadata::suspends_markup(tag_name)) {
        m_state = State::RawText;
        m_rawtext_tag = tag_name;
    } else {
        m_state = State::Data;
    }
    out = emit_tag(false, self_closing, tag_name, std::move(attrs));
    return true;
}

bool Tokenizer::handle_rawtext_state(Token& out) {
    // Consume up to the matching case-insensitive end tag (</name followed by a
    // whitespace, '>', '/', or EOF); everything before it is literal text.
    const size_t start = m_pos;
    const size_t name_len = m_rawtext_tag.length();
    while (m_pos < m_input.length()) {
        if (peek_char() == '<' && peek_char(1) == '/' && m_pos + 2 + name_len <= m_input.length() &&
            Core::Utils::equals_ignore_case(m_input.substr(m_pos + 2, name_len), m_rawtext_tag)) {
            const char after = peek_char(2 + name_len);
            if (after == '\0' || after == '>' || after == '/' || Utils::is_html_whitespace(after)) {
                break;
            }
        }
        consume_char();
    }
    std::string_view text = m_input.substr(start, m_pos - start);
    // The end tag that follows is parsed normally in the Data state.
    m_state = State::Data;
    if (text.empty()) {
        return false;
    }
    out = Token{TokenType::CharacterData, CharacterDataToken{text}};
    return true;
}

bool Tokenizer::handle_end_tag_open_state(Token& out) {
    const size_t tag_start = m_pos;
    std::string_view tag_name;
    parse_tag_name(tag_name);
    if (tag_name.empty()) {
        size_t end = m_input.find('>', tag_start);
        const size_t start = tag_start >= 2 ? tag_start - 2 : 0;
        size_t end_pos = m_input.size();
        if (end != std::string_view::npos) {
            end_pos = end + 1;
        }
        m_pos = end_pos;
        std::string_view text = m_input.substr(start, end_pos - start);
        m_state = State::Data;
        out = Token{TokenType::CharacterData, CharacterDataToken{std::string_view{text}}};
        return true;
    }
    skip_until('>');
    m_state = State::Data;
    out = emit_tag(true, false, tag_name, {});
    return true;
}

void Tokenizer::skip_directive_or_comment() {
    if (peek_char(1) == '-' && peek_char(2) == '-') {
        consume_char();  // '!'
        consume_char();  // '-'
        consume_char();  // '-'
        while (!eof()) {
            if (peek_char() == '-' && peek_char(1) == '-' && peek_char(2) == '>') {
                consume_char();
                consume_char();
                consume_char();
                break;
            }
            consume_char();
        }
        return;
    }
    skip_until('>');
}

void Tokenizer::skip_until(char terminal) {
    while (!eof() && consume_char() != terminal) {
    }
}

Token Tokenizer::next_token() {
    while (!eof()) {
        switch (m_state) {
            case State::Data: {
                Token token;
                if (handle_data_state(token)) return token;
                break;
            }
            case State::TagOpen: {
                Token token;
                if (handle_tag_open_state(token)) return token;
                break;
            }
            case State::EndTagOpen: {
                Token token;
                if (handle_end_tag_open_state(token)) return token;
                break;
            }
            case State::RawText: {
                Token token;
                if (handle_rawtext_state(token)) return token;
                break;
            }
            default:
                m_state = State::Data;
                break;
        }
    }
    // A document ending in "<" or "</" keeps those characters as text, per the
    // spec's EOF handling in the two tag-open states; they used to vanish.
    if (m_state == State::TagOpen || m_state == State::EndTagOpen) {
        const size_t length = m_state == State::TagOpen ? 1 : 2;
        m_state = State::Data;
        return Token{TokenType::CharacterData, CharacterDataToken{m_input.substr(m_input.size() - length, length)}};
    }
    return Token{TokenType::EndOfFile, EndOfFileToken{}};
}

}  // namespace Hummingbird::Html
