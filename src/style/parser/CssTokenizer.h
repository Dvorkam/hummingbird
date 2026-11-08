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
    End,
};

struct Token {
    TokenType type;
    std::string_view lexeme;
};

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
    bool try_url_token(std::vector<Token>& tokens);
    Token emit_single(TokenType type, std::string_view lexeme);
    bool consume_simple_token(std::vector<Token>& tokens);

    std::string_view m_input;
    size_t m_pos = 0;
};

}  // namespace Hummingbird::Css
