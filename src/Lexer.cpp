#include "Lexer.hpp"
#include <cctype>
#include <string>

namespace nz {

const std::unordered_map<std::string_view, TokenType> Lexer::keywords_ = {
    {"int", TokenType::KwInt},
    {"bool", TokenType::KwBool},
    {"double", TokenType::KwDouble},
    {"string", TokenType::KwString},
    {"void", TokenType::KwVoid},
    {"const", TokenType::KwConst},
    {"class", TokenType::KwClass},
    {"extends", TokenType::KwExtends},
    {"interface", TokenType::KwInterface},
    {"abstract", TokenType::KwAbstract},
    {"implements", TokenType::KwImplements},
    {"override", TokenType::KwOverride},
    {"static", TokenType::KwStatic},
    {"struct", TokenType::KwStruct},
    {"if", TokenType::KwIf},
    {"else", TokenType::KwElse},
    {"switch", TokenType::KwSwitch},
    {"case", TokenType::KwCase},
    {"for", TokenType::KwFor},
    {"while", TokenType::KwWhile},
    {"do", TokenType::KwDo},
    {"break", TokenType::KwBreak},
    {"continue", TokenType::KwContinue},
    {"try", TokenType::KwTry},
    {"catch", TokenType::KwCatch},
    {"throw", TokenType::KwThrow},
    {"return", TokenType::KwReturn},
    {"import", TokenType::KwImport},
    {"package", TokenType::KwPackage},
    {"this", TokenType::KwThis},
    {"true", TokenType::KwTrue},
    {"false", TokenType::KwFalse},
    {"null", TokenType::KwNull},
    {"public", TokenType::KwPublic},
    {"private", TokenType::KwPrivate},
    {"protected", TokenType::KwProtected},
};

Lexer::Lexer(std::string_view source) : source_(source) {}

char Lexer::peek(size_t offset) const {
    if (pos_ + offset >= source_.size()) return '\0';
    return source_[pos_ + offset];
}

char Lexer::advance() {
    if (pos_ >= source_.size()) return '\0';
    char c = source_[pos_++];
    if (c == '\n') {
        ++line_;
        column_ = 1;
    } else {
        ++column_;
    }
    return c;
}

bool Lexer::match(char expected) {
    if (peek() == expected) {
        advance();
        return true;
    }
    return false;
}

Token Lexer::makeToken(TokenType type, size_t start, size_t end, bool interp) const {
    // column_ is already advanced past the token, so we approximate the start column.
    // For precise diagnostics the parser can refine later.
    (void)end;
    return Token(type, source_.substr(start, end - start), tokenLine_, tokenColumn_, interp);
}

Token Lexer::errorToken(std::string_view msg, size_t /*start*/) const {
    return Token(TokenType::Error, msg, tokenLine_, tokenColumn_);
}

void Lexer::skipWhitespaceAndComments() {
    while (true) {
        char c = peek();
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            advance();
            continue;
        }
        // // line comment
        if (c == '/' && peek(1) == '/') {
            while (peek() != '\n' && peek() != '\0') advance();
            continue;
        }
        // /* block comment */
        if (c == '/' && peek(1) == '*') {
            tokenLine_ = line_; tokenColumn_ = column_;
            advance(); advance(); // consume /*
            while (!(peek() == '*' && peek(1) == '/') && peek() != '\0') {
                advance();
            }
            if (peek() == '*') { advance(); advance(); } // */
            else unterminatedComment_ = true;
            continue;
        }
        break;
    }
}

Token Lexer::scanIdentifierOrKeyword(size_t start) {
    while (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_') {
        advance();
    }
    std::string_view text = source_.substr(start, pos_ - start);
    auto it = keywords_.find(text);
    if (it != keywords_.end()) {
        return makeToken(it->second, start, pos_);
    }
    return makeToken(TokenType::Ident, start, pos_);
}

Token Lexer::scanNumber(size_t start) {
    // Hex: 0xFFF / 0Xabc (leading 0 already consumed by caller via advance in nextToken,
    // but start points at that 0; peek() is the next char)
    // When called, the first digit is already consumed (pos_ after first char).
    // source_[start] is the first character of the literal.

    // If we started with '0' and next is x/X → hexadecimal
    if (source_[start] == '0' && (peek() == 'x' || peek() == 'X')) {
        advance(); // x
        size_t digits = 0;
        while (std::isxdigit(static_cast<unsigned char>(peek()))) {
            advance();
            digits++;
        }
        if (digits == 0) {
            return errorToken("Invalid hex literal: expected digits after 0x", start);
        }
        return makeToken(TokenType::IntLiteral, start, pos_);
    }

    bool isDouble = false;
    while (std::isdigit(static_cast<unsigned char>(peek()))) advance();

    if (peek() == '.' && std::isdigit(static_cast<unsigned char>(peek(1)))) {
        isDouble = true;
        advance(); // .
        while (std::isdigit(static_cast<unsigned char>(peek()))) advance();
    }

    // simple exponent support
    if (peek() == 'e' || peek() == 'E') {
        isDouble = true;
        advance();
        if (peek() == '+' || peek() == '-') advance();
        size_t exponentStart = pos_;
        while (std::isdigit(static_cast<unsigned char>(peek()))) advance();
        if (pos_ == exponentStart) {
            return errorToken("Invalid exponent: expected at least one digit", start);
        }
    }

    return makeToken(isDouble ? TokenType::DoubleLiteral : TokenType::IntLiteral, start, pos_);
}

// Binary Bx0101 / Octal Cx9876 (prefix letter already at source_[start])
Token Lexer::scanPrefixedInt(size_t start, int base) {
    // source_[start] is 'B'/'b' or 'C'/'c'; next must be x/X then digits
    if (peek() != 'x' && peek() != 'X') {
        // Not a prefixed literal – fall back to identifier
        return scanIdentifierOrKeyword(start);
    }
    advance(); // consume x
    size_t digits = 0;
    if (base == 2) {
        while (peek() == '0' || peek() == '1') { advance(); digits++; }
    } else if (base == 8) {
        while (peek() >= '0' && peek() <= '7') { advance(); digits++; }
    } else {
        while (std::isxdigit(static_cast<unsigned char>(peek()))) { advance(); digits++; }
    }
    if (digits == 0) {
        return errorToken("Invalid prefixed integer: expected digits after prefix", start);
    }
    // Trailing alnum would make it an identifier – reject or treat as ident
    if (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_') {
        // e.g. Bx0101abc → identifier
        return scanIdentifierOrKeyword(start);
    }
    return makeToken(TokenType::IntLiteral, start, pos_);
}

Token Lexer::scanString(size_t start, char quote) {
    // Opening quote (" or ') already consumed
    bool hasInterp = false;
    while (peek() != quote && peek() != '\0') {
        if (peek() == '\\') {
            advance(); // skip escape
            if (peek() != '\0') advance();
            continue;
        }
        if (peek() == '{') {
            hasInterp = true;
            // We only mark the string; the parser will later split interpolations.
        }
        advance();
    }

    if (peek() != quote) {
        return errorToken("Unterminated string literal", start);
    }
    advance(); // closing quote

    // lexeme = content without the surrounding quotes
    return makeToken(TokenType::StringLiteral, start + 1, pos_ - 1, hasInterp);
}

Token Lexer::nextToken() {
    skipWhitespaceAndComments();

    size_t start = pos_;
    if (!unterminatedComment_) { tokenLine_ = line_; tokenColumn_ = column_; }
    char c = advance();

    if (unterminatedComment_) {
        unterminatedComment_ = false;
        return errorToken("Unterminated block comment", start);
    }
    if (c == '\0') return makeToken(TokenType::Eof, start, pos_);

    // Prefixed integers: Bx0101 (binary), Cx9876 (octal) — before identifier scan
    if ((c == 'B' || c == 'b') && (peek() == 'x' || peek() == 'X')) {
        return scanPrefixedInt(start, 2);
    }
    if ((c == 'C' || c == 'c') && (peek() == 'x' || peek() == 'X')) {
        return scanPrefixedInt(start, 8);
    }

    // Identifiers / keywords
    if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
        return scanIdentifierOrKeyword(start);
    }

    // Numbers (including 0x hex)
    if (std::isdigit(static_cast<unsigned char>(c))) {
        return scanNumber(start);
    }

    // String
    if (c == '"' || c == '\'') {
        return scanString(start, c);
    }

    // Two-character operators
    switch (c) {
        case '+':
            if (match('+')) return makeToken(TokenType::PlusPlus, start, pos_);
            if (match('=')) return makeToken(TokenType::PlusEq, start, pos_);
            return makeToken(TokenType::Plus, start, pos_);
        case '-':
            if (match('-')) return makeToken(TokenType::MinusMinus, start, pos_);
            if (match('=')) return makeToken(TokenType::MinusEq, start, pos_);
            return makeToken(TokenType::Minus, start, pos_);
        case '*':
            if (match('=')) return makeToken(TokenType::StarEq, start, pos_);
            return makeToken(TokenType::Star, start, pos_);
        case '/':
            if (match('=')) return makeToken(TokenType::SlashEq, start, pos_);
            return makeToken(TokenType::Slash, start, pos_);
        case '%':
            if (match('=')) return makeToken(TokenType::PercentEq, start, pos_);
            return makeToken(TokenType::Percent, start, pos_);
        case '=':
            if (match('=')) return makeToken(TokenType::EqEq, start, pos_);
            if (match('>')) return makeToken(TokenType::Arrow, start, pos_);
            return makeToken(TokenType::Assign, start, pos_);
        case '!':
            if (match('=')) return makeToken(TokenType::NotEq, start, pos_);
            return makeToken(TokenType::Not, start, pos_);
        case '<':
            if (match('=')) return makeToken(TokenType::Le, start, pos_);
            if (match('<')) {
                if (match('=')) return makeToken(TokenType::ShlEq, start, pos_);
                return makeToken(TokenType::Shl, start, pos_);
            }
            return makeToken(TokenType::Lt, start, pos_);
        case '>':
            if (match('=')) return makeToken(TokenType::Ge, start, pos_);
            if (match('>')) {
                if (match('=')) return makeToken(TokenType::ShrEq, start, pos_);
                return makeToken(TokenType::Shr, start, pos_);
            }
            return makeToken(TokenType::Gt, start, pos_);
        case '|':
            if (match('|')) return makeToken(TokenType::OrOr, start, pos_);
            if (match('=')) return makeToken(TokenType::BitOrEq, start, pos_);
            return makeToken(TokenType::BitOr, start, pos_);
        case '&':
            if (match('&')) return makeToken(TokenType::AndAnd, start, pos_);
            if (match('=')) return makeToken(TokenType::BitAndEq, start, pos_);
            return makeToken(TokenType::BitAnd, start, pos_);
        case '^':
            if (match('=')) return makeToken(TokenType::BitXorEq, start, pos_);
            return makeToken(TokenType::BitXor, start, pos_);
        case '~': return makeToken(TokenType::BitNot, start, pos_);
        case '?': return makeToken(TokenType::Question, start, pos_);
        case ':': return makeToken(TokenType::Colon, start, pos_);

        case '(': return makeToken(TokenType::LParen, start, pos_);
        case ')': return makeToken(TokenType::RParen, start, pos_);
        case '{': return makeToken(TokenType::LBrace, start, pos_);
        case '}': return makeToken(TokenType::RBrace, start, pos_);
        case '[': return makeToken(TokenType::LBracket, start, pos_);
        case ']': return makeToken(TokenType::RBracket, start, pos_);
        case ';': return makeToken(TokenType::Semicolon, start, pos_);
        case ',': return makeToken(TokenType::Comma, start, pos_);
        case '.': return makeToken(TokenType::Dot, start, pos_);
    }

    return errorToken(std::string("Unexpected character: ") + c, start);
}

Token Lexer::peekToken() {
    // Simple (non-destructive) peek by saving/restoring state
    size_t savedPos = pos_;
    int savedLine = line_;
    int savedCol = column_;
    int savedTokenLine = tokenLine_, savedTokenCol = tokenColumn_;
    bool savedCommentError = unterminatedComment_;
    Token t = nextToken();
    pos_ = savedPos;
    line_ = savedLine;
    column_ = savedCol;
    tokenLine_ = savedTokenLine; tokenColumn_ = savedTokenCol;
    unterminatedComment_ = savedCommentError;
    return t;
}

Token Lexer::peekSecondToken() {
    size_t savedPos = pos_;
    int savedLine = line_;
    int savedCol = column_;
    int savedTokenLine = tokenLine_, savedTokenCol = tokenColumn_;
    bool savedCommentError = unterminatedComment_;
    nextToken();
    Token t = nextToken();
    pos_ = savedPos;
    line_ = savedLine;
    column_ = savedCol;
    tokenLine_ = savedTokenLine; tokenColumn_ = savedTokenCol;
    unterminatedComment_ = savedCommentError;
    return t;
}

} // namespace nz
