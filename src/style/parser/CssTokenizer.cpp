#include "style/parser/CssTokenizer.h"

#include <cctype>

#include "core/utils/Utf8Utils.h"

namespace Hummingbird::Css {

namespace {

// css-syntax-3 §4.2 defines an ident code point as a letter, a digit, `-`, `_`,
// or ANY code point at or above U+0080. The non-ASCII half was missing, which
// meant `.položka` tokenized as the class `polo` — the identifier ended at the
// first byte of `ž`, since `isalnum` is false for it in the C locale. Bytes are
// enough to decide this: every byte of a multi-byte UTF-8 sequence is >= 0x80.
bool is_identifier_char(char c) {
    const unsigned char byte = static_cast<unsigned char>(c);
    return std::isalnum(byte) || c == '-' || c == '_' || byte >= 0x80;
}

// An ident-START code point (css-syntax-3 §4.2): a letter, `_`, or non-ASCII.
// Deliberately NOT `-` or `\` — whether those begin an identifier depends on
// what follows them, which is `Tokenizer::starts_identifier`'s job.
bool is_identifier_start_char(char c) {
    const unsigned char byte = static_cast<unsigned char>(c);
    return std::isalpha(byte) || c == '_' || byte >= 0x80;
}

bool is_hex_digit(char c) {
    return std::isxdigit(static_cast<unsigned char>(c)) != 0;
}

uint32_t hex_value(char c) {
    if (c >= '0' && c <= '9') return static_cast<uint32_t>(c - '0');
    return static_cast<uint32_t>(std::tolower(static_cast<unsigned char>(c)) - 'a' + 10);
}

bool is_newline(char c) {
    return c == '\n' || c == '\r' || c == '\f';
}

}  // namespace

namespace {

// CSSOM "serialize a string": the quote and the backslash are escaped, and so
// is every control character, as a hex escape followed by a space.
void append_quoted(std::string& out, std::string_view contents) {
    static constexpr char kHex[] = "0123456789abcdef";
    out.push_back('"');
    for (const char c : contents) {
        const unsigned char byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(c);
        } else if (byte < 0x20 || byte == 0x7F) {
            out.push_back('\\');
            if (byte >= 0x10) out.push_back(kHex[byte >> 4]);
            out.push_back(kHex[byte & 0xF]);
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    out.push_back('"');
}

}  // namespace

void append_source_text(std::string& out, const Token& token) {
    if (token.type == TokenType::String) {
        append_quoted(out, token.lexeme);
        return;
    }
    // A `Url` lexeme is only what was between the parens. Written back bare,
    // `--bg: url(a.png)` stored `a.png`, and `background: var(--bg)` received
    // a word instead of an image (T-CSS-VAR-URL-1). Quoted, it reads back as
    // the same url whatever characters it holds.
    if (token.type == TokenType::Url) {
        out.append("url(");
        append_quoted(out, token.lexeme);
        out.push_back(')');
        return;
    }
    out.append(token.lexeme);
}

Tokenizer::Tokenizer(std::string_view input) : m_input(input) {}

char Tokenizer::peek() const {
    if (m_pos >= m_input.size()) return '\0';
    return m_input[m_pos];
}

char Tokenizer::peek_next(size_t offset) const {
    size_t index = m_pos + offset;
    if (index >= m_input.size()) return '\0';
    return m_input[index];
}

char Tokenizer::advance() {
    if (m_pos >= m_input.size()) return '\0';
    return m_input[m_pos++];
}

bool Tokenizer::eof() const {
    return m_pos >= m_input.size();
}

void Tokenizer::skip_whitespace() {
    while (!eof() && std::isspace(static_cast<unsigned char>(peek()))) {
        advance();
    }
}

// css-syntax-3 §4.3.8: a backslash begins a valid escape unless what follows is
// a newline (or nothing at all).
bool Tokenizer::is_valid_escape_at(size_t offset) const {
    if (peek_next(offset) != '\\') {
        return false;
    }
    const char next = peek_next(offset + 1);
    return next != '\0' && next != '\n' && next != '\r' && next != '\f';
}

// css-syntax-3 §4.3.9, "would start an ident sequence". It has to look past the
// first character — which is exactly the point, and why it is a member rather
// than a free predicate like `is_identifier_start_char`.
//
// **Getting this wrong hangs the tokenizer.** An earlier attempt let `\` start
// an identifier unconditionally; `identifier()` then consumed nothing when the
// escape turned out to be invalid, returned an empty token, and the main loop
// went round again on the same character forever, appending tokens until the
// process ran out of memory. A stylesheet containing a backslash before a
// newline is enough to trigger it, so the guarantee that matters here is that
// every branch either starts a token that consumes input or declines, letting
// the caller skip the character.
bool Tokenizer::starts_identifier() const {
    const char c = peek();
    if (c == '-') {
        // `--custom-property`, `-webkit-foo` and `-\6d s` all begin here, and so
        // — deliberately — does a LONE dash, which css-syntax-3 makes a
        // delim-token instead.
        //
        // `calc(100% - 20px)` depends on the difference. This tokenizer has a
        // `Plus` token but no `Minus`, so the calc parser reads subtraction as
        // an Identifier whose lexeme is "-"; making the dash spec-correct here
        // silently deleted the operator and broke every `calc()` with a
        // subtraction in it. Filed as `T-CSS-MINUS-TOKEN-1` — the fix belongs
        // with the calc parser, not with an escape-handling change.
        return true;
    }
    return is_identifier_start_char(c) || is_valid_escape_at(0);
}

// css-syntax-3 §4.3.7, with the backslash already consumed.
void Tokenizer::consume_escaped_code_point(std::string& out) {
    if (eof()) {
        Core::Utils::append_utf8(out, 0xFFFD);  // parse error
        return;
    }
    if (!is_hex_digit(peek())) {
        // The escaped character, verbatim — the whole CODE POINT, not one byte,
        // or `\é` would decode to half of one.
        const size_t end = Core::Utils::next_codepoint(m_input, m_pos);
        out.append(m_input.substr(m_pos, end - m_pos));
        m_pos = end;
        return;
    }
    uint32_t value = 0;
    for (int digits = 0; digits < 6 && !eof() && is_hex_digit(peek()); ++digits) {
        value = value * 16 + hex_value(advance());
    }
    // ONE whitespace character after the digits terminates the escape and is
    // eaten with it. That rule is what makes Tailwind's `.\32 xl\:flex` mean the
    // class `2xl:flex` and not `2 xl:flex` — the space is punctuation, not text.
    if (!eof() && std::isspace(static_cast<unsigned char>(peek()))) {
        advance();
    }
    Core::Utils::append_utf8(out, value);
}

Token Tokenizer::identifier(std::deque<std::string>& decoded) {
    const size_t start = m_pos;
    // Fast path. Almost every identifier is escape-free, and for those the
    // lexeme is a view straight into the source and costs nothing.
    while (!eof() && is_identifier_char(peek())) {
        advance();
    }
    if (!is_valid_escape_at(0)) {
        return Token{TokenType::Identifier, m_input.substr(start, m_pos - start)};
    }

    // Slow path: the identifier contains at least one escape, so its text is
    // not a substring of the source and needs storage of its own. Whatever the
    // fast path already scanned is carried over rather than re-read.
    std::string& text = decoded.emplace_back(m_input.substr(start, m_pos - start));
    while (!eof()) {
        if (is_identifier_char(peek())) {
            text.push_back(advance());
            continue;
        }
        if (!is_valid_escape_at(0)) {
            break;
        }
        advance();  // the backslash
        consume_escaped_code_point(text);
    }
    return Token{TokenType::Identifier, std::string_view(text)};
}

Token Tokenizer::number() {
    size_t start = m_pos;
    if (peek() == '+' || peek() == '-') {
        advance();
    }
    bool seen_dot = false;
    while (!eof()) {
        char c = peek();
        if (std::isdigit(static_cast<unsigned char>(c))) {
            advance();
        } else if (c == '.' && !seen_dot) {
            seen_dot = true;
            advance();
        } else {
            break;
        }
    }
    return Token{TokenType::Number, m_input.substr(start, m_pos - start)};
}

// css-syntax-3 §4.3.5, with the cursor on the opening quote. Everything up to
// the matching quote is the string's contents and nothing else: a `/*`, `{`,
// `}`, `;` or the other kind of quote inside it is text. The contents are a
// view into the source unless they contain an escape, as for identifiers.
//
// Two ways to end early, both from the spec. End of input ends the string where
// it is (a parse error, but still a string). An unescaped newline makes a
// BAD-string and is NOT consumed, so the next line tokenizes normally and a
// missing quote costs one declaration instead of the rest of the sheet.
Token Tokenizer::string_token(std::deque<std::string>& decoded) {
    const size_t open = m_pos;
    const char quote = advance();
    const size_t start = m_pos;
    while (!eof() && peek() != quote && peek() != '\\' && !is_newline(peek())) {
        advance();
    }
    if (eof() || peek() == quote) {
        const std::string_view contents = m_input.substr(start, m_pos - start);
        advance();  // the closing quote, if there is one
        return Token{TokenType::String, contents};
    }
    if (is_newline(peek())) {
        return Token{TokenType::BadString, m_input.substr(open, m_pos - open)};
    }

    // Slow path: an escape, so the contents need storage of their own.
    std::string& text = decoded.emplace_back(m_input.substr(start, m_pos - start));
    while (!eof()) {
        const char c = peek();
        if (c == quote) {
            advance();
            break;
        }
        if (is_newline(c)) {
            return Token{TokenType::BadString, m_input.substr(open, m_pos - open)};
        }
        if (c != '\\') {
            text.push_back(advance());
            continue;
        }
        advance();  // the backslash
        if (eof()) {
            break;  // a backslash at end of input contributes nothing
        }
        if (is_newline(peek())) {
            // An escaped newline is a line continuation: it contributes nothing.
            const char newline = advance();
            if (newline == '\r' && peek() == '\n') {
                advance();
            }
            continue;
        }
        consume_escaped_code_point(text);
    }
    return Token{TokenType::String, std::string_view(text)};
}

Token Tokenizer::emit_single(TokenType type, std::string_view lexeme) {
    advance();
    return Token{type, lexeme};
}

bool Tokenizer::try_url_token(TokenStream& stream) {
    std::vector<Token>& tokens = stream.tokens;
    if (m_pos + 3 > m_input.size()) {
        return false;
    }
    char c0 = static_cast<char>(std::tolower(static_cast<unsigned char>(m_input[m_pos])));
    char c1 = static_cast<char>(std::tolower(static_cast<unsigned char>(m_input[m_pos + 1])));
    char c2 = static_cast<char>(std::tolower(static_cast<unsigned char>(m_input[m_pos + 2])));
    if (c0 != 'u' || c1 != 'r' || c2 != 'l') {
        return false;
    }
    size_t cursor = m_pos + 3;
    while (cursor < m_input.size() && std::isspace(static_cast<unsigned char>(m_input[cursor]))) {
        ++cursor;
    }
    if (cursor >= m_input.size() || m_input[cursor] != '(') {
        return false;
    }
    ++cursor;
    while (cursor < m_input.size() && std::isspace(static_cast<unsigned char>(m_input[cursor]))) {
        ++cursor;
    }
    size_t content_start = cursor;
    if (cursor < m_input.size() && (m_input[cursor] == '"' || m_input[cursor] == '\'')) {
        // `url("...")`: the quoted part is an ordinary string, escapes and all,
        // read by the one string reader rather than a second quote scanner.
        const size_t url_start = m_pos;
        m_pos = cursor;
        const Token quoted = string_token(stream.decoded);
        skip_whitespace();
        if (quoted.type != TokenType::String || peek() != ')') {
            m_pos = url_start;
            return false;
        }
        advance();  // ')'
        tokens.push_back({TokenType::Url, quoted.lexeme});
        return true;
    }

    while (cursor < m_input.size() && m_input[cursor] != ')') {
        ++cursor;
    }
    if (cursor >= m_input.size()) {
        return false;
    }
    size_t content_end = cursor;
    while (content_end > content_start && std::isspace(static_cast<unsigned char>(m_input[content_end - 1]))) {
        --content_end;
    }
    m_pos = cursor + 1;
    tokens.push_back({TokenType::Url, m_input.substr(content_start, content_end - content_start)});
    return true;
}

bool Tokenizer::consume_simple_token(std::vector<Token>& tokens) {
    switch (peek()) {
        case '*':
            tokens.push_back(emit_single(TokenType::Star, "*"));
            return true;
        case '{':
            tokens.push_back(emit_single(TokenType::LBrace, "{"));
            return true;
        case '}':
            tokens.push_back(emit_single(TokenType::RBrace, "}"));
            return true;
        case '(':
            tokens.push_back(emit_single(TokenType::LParen, "("));
            return true;
        case ')':
            tokens.push_back(emit_single(TokenType::RParen, ")"));
            return true;
        case '[':
            tokens.push_back(emit_single(TokenType::LBracket, "["));
            return true;
        case ']':
            tokens.push_back(emit_single(TokenType::RBracket, "]"));
            return true;
        case ',':
            tokens.push_back(emit_single(TokenType::Comma, ","));
            return true;
        case ':':
            tokens.push_back(emit_single(TokenType::Colon, ":"));
            return true;
        case ';':
            tokens.push_back(emit_single(TokenType::Semicolon, ";"));
            return true;
        case '.':
            tokens.push_back(emit_single(TokenType::Dot, "."));
            return true;
        case '#':
            tokens.push_back(emit_single(TokenType::Hash, "#"));
            return true;
        case '%':
            tokens.push_back(emit_single(TokenType::Percent, "%"));
            return true;
        case '>':
            tokens.push_back(emit_single(TokenType::Greater, ">"));
            return true;
        case '~':
            tokens.push_back(emit_single(TokenType::Tilde, "~"));
            return true;
        case '+':
            // A '+' starting a number is consumed by the number path first.
            tokens.push_back(emit_single(TokenType::Plus, "+"));
            return true;
        case '@':
            tokens.push_back(emit_single(TokenType::At, "@"));
            return true;
        case '!':
            tokens.push_back(emit_single(TokenType::Bang, "!"));
            return true;
        case '/':
            tokens.push_back(emit_single(TokenType::Slash, "/"));
            return true;
        // The attribute-selector operators (`=`, `^=`, `$=`, `|=`; `~=` and
        // `*=` reuse Tilde and Star). Every other character with no token of
        // its own is still skipped.
        case '=':
            tokens.push_back(emit_single(TokenType::Delim, "="));
            return true;
        case '^':
            tokens.push_back(emit_single(TokenType::Delim, "^"));
            return true;
        case '$':
            tokens.push_back(emit_single(TokenType::Delim, "$"));
            return true;
        case '|':
            tokens.push_back(emit_single(TokenType::Delim, "|"));
            return true;
        default:
            return false;
    }
}

// css-syntax-3 §4.3.2: a comment is consumed and produces NO token; one left
// open runs to the end of the input.
//
// Comments used to be tokenized as their text — `/`, `*`, then every word —
// which is how a commented-out declaration was APPLIED: in
// `color: red; /* color: blue; */` the parser skipped the stray `/` and `*`,
// found `color: blue` and let it win. Commented-out rules took effect the same
// way. Between rules the damage was usually hidden, only because the parser's
// one-token error recovery happened to walk over the words.
bool Tokenizer::skip_comment() {
    if (peek() != '/' || peek_next() != '*') {
        return false;
    }
    const size_t close = m_input.find("*/", m_pos + 2);
    m_pos = close == std::string_view::npos ? m_input.size() : close + 2;
    return true;
}

// `<!--` and `-->` (CDO/CDC, css-syntax-3 §4.3.1) are what an old page wraps its
// `<style>` contents in to hide them from pre-CSS browsers. They mean nothing,
// and tokenized as text the `--` read as an identifier that became the first
// selector of the following rule — so the first rule of every such sheet was
// lost.
bool Tokenizer::skip_cdo_cdc() {
    if (m_input.substr(m_pos).starts_with("<!--")) {
        m_pos += 4;
        return true;
    }
    if (m_input.substr(m_pos).starts_with("-->")) {
        m_pos += 3;
        return true;
    }
    return false;
}

TokenStream Tokenizer::tokenize() {
    TokenStream stream;
    std::vector<Token>& tokens = stream.tokens;
    tokens.reserve(m_input.size() + 1);
    while (!eof()) {
        if (skip_comment() || skip_cdo_cdc()) {
            continue;
        }
        if (std::isspace(static_cast<unsigned char>(peek()))) {
            size_t start = m_pos;
            skip_whitespace();
            tokens.push_back({TokenType::Whitespace, m_input.substr(start, m_pos - start)});
            continue;
        }
        if (try_url_token(stream)) {
            continue;
        }
        char c = peek();
        if (c == '"' || c == '\'') {
            tokens.push_back(string_token(stream.decoded));
            continue;
        }
        char next = peek_next();
        bool starts_number =
            std::isdigit(static_cast<unsigned char>(c)) ||
            (c == '.' && std::isdigit(static_cast<unsigned char>(next))) ||
            ((c == '+' || c == '-') && (std::isdigit(static_cast<unsigned char>(next)) ||
                                        (next == '.' && std::isdigit(static_cast<unsigned char>(peek_next(2))))));
        if (starts_number) {
            tokens.push_back(number());
            continue;
        }
        if (consume_simple_token(tokens)) continue;
        if (starts_identifier()) {
            tokens.push_back(identifier(stream.decoded));
        } else {
            // Unknown character; skip it. A backslash reaches here only when it
            // begins no valid escape — and it MUST reach here in that case, or
            // `identifier` would consume nothing and this loop would never end.
            advance();
        }
    }
    tokens.push_back({TokenType::End, ""});
    return stream;
}

}  // namespace Hummingbird::Css
