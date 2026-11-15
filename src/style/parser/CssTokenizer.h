#pragma once

#include <stddef.h>

#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace Hummingbird::Css {

enum class TokenType {
    Whitespace,
    Identifier,
    Number,
    LBrace,
    RBrace,
    // Real paren tokens (T-CSS-PAREN-TOKENS-1). They used to be DROPPED, which
    // meant functional notation had no boundaries: `repeat()` had to greedily
    // consume the rest of a track list, and `var(--x), georgia` was
    // indistinguishable from `var(--x, georgia)`.
    LParen,
    RParen,
    // Real bracket tokens, for the same reason. Dropped, an attribute selector
    // vanished WITHOUT invalidating its rule: `[dir=rtl] .x` arrived as
    // `dir rtl .x`, the parser stopped after `dir`, recovered from the next
    // token, and applied the rule to every `.x` on the page.
    LBracket,
    RBracket,
    Comma,
    Colon,
    Semicolon,
    Dot,
    Hash,
    Star,
    Greater,
    Tilde,
    Plus,
    Percent,
    At,
    Bang,
    Slash,
    Url,
    // A quoted string (css-syntax-3 §4.3.5), consumed WHOLE. Its lexeme is the
    // decoded CONTENTS: quotes removed, escapes resolved. Before this token
    // existed the quotes were dropped and the contents tokenized as CSS, so a
    // `/*` inside `content: "/*"` opened a comment and a `{` inside
    // `content: "{"` opened a block, each swallowing every rule after it.
    String,
    // A string cut short by an unescaped newline. Its lexeme is the raw source
    // from the opening quote up to (not including) the newline, which is left
    // to be tokenized normally — that is what confines the damage to one
    // declaration. A declaration containing one is invalid and is dropped.
    BadString,
    // One of the attribute-selector operator characters `=`, `^`, `$` or `|`
    // (css-syntax-3's delim-token, for just these four). They used to be
    // skipped as unknown characters, which made `[a=v]` indistinguishable from
    // `[a v]` and `[a^=v]` from `[a=v]`; the lexeme is the character.
    Delim,
    End,
};

struct Token {
    TokenType type;
    // Normally the token's source text. The exceptions: a `String` carries its
    // decoded contents, a `Url` the text between its parens or quotes, and an
    // escaped identifier its decoded name. Rebuild source text with
    // `append_source_text`, which re-quotes a `String` and rebuilds the
    // `url("...")` around a `Url`.
    std::string_view lexeme;
};

// Appends `token` as CSS source text: a `String` is re-quoted and re-escaped
// (CSSOM's "serialize a string"), so its contents can never be read back as
// anything but a string; a `Url` is written as `url("...")` the same way.
// Everything else contributes its lexeme.
void append_source_text(std::string& out, const Token& token);

// Tokens plus the storage some of their lexemes point into.
//
// A lexeme is normally a substring of the source and costs nothing. An
// identifier containing an ESCAPE is the exception: `.hover\:bg-black` names a
// class called `hover:bg-black`, and that text appears nowhere in the source, so
// it needs somewhere of its own to live.
//
// The two travel together as one value because a view into `decoded` must not
// outlive it. A `deque`, not a `vector` or one big `string`: appending must not
// move what was appended earlier, and "the reserve is always big enough" is the
// kind of invariant that becomes a use-after-free two refactors later.
struct TokenStream {
    std::vector<Token> tokens;
    std::deque<std::string> decoded;
};

class Tokenizer {
public:
    explicit Tokenizer(std::string_view input);
    TokenStream tokenize();

private:
    char peek() const;
    char peek_next(size_t offset = 1) const;
    char advance();
    bool eof() const;
    void skip_whitespace();
    // Each steps over one construct that produces no token at all, returning
    // whether it did.
    bool skip_comment();
    bool skip_cdo_cdc();
    Token identifier(std::deque<std::string>& decoded);
    // Is there a valid escape starting `offset` characters ahead of the cursor?
    bool is_valid_escape_at(size_t offset) const;
    // Would the cursor's next few characters begin an identifier? Must be asked
    // BEFORE calling `identifier`, which assumes the answer is yes.
    bool starts_identifier() const;
    // With the backslash already consumed: decodes one escape into `out`.
    void consume_escaped_code_point(std::string& out);
    Token number();
    // With the cursor on an opening quote: consumes the whole string.
    Token string_token(std::deque<std::string>& decoded);
    bool try_url_token(TokenStream& stream);
    Token emit_single(TokenType type, std::string_view lexeme);
    bool consume_simple_token(std::vector<Token>& tokens);

    std::string_view m_input;
    size_t m_pos = 0;
};

}  // namespace Hummingbird::Css
