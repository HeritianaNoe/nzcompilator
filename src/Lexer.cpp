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
    int col = column_ - static_cast<int>(end - start);
    if (col < 1) col = 1;
    return Token(type, source_.substr(start, end - start), line_, col, interp);
}

Token Lexer::errorToken(std::string_view msg, size_t /*start*/) const {
    return Token(TokenType::Error, msg, line_, column_);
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
            advance(); advance(); // consume /*
            while (!(peek() == '*' && peek(1) == '/') && peek() != '\0') {
                advance();
            }
            if (peek() == '*') { advance(); advance(); } // */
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
        while (std::isdigit(static_cast<unsigned char>(peek()))) advance();
    }

    return makeToken(isDouble ? TokenType::DoubleLiteral : TokenType::IntLiteral, start, pos_);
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
    char c = advance();

    if (c == '\0') return makeToken(TokenType::Eof, start, pos_);

    // Identifiers / keywords
    if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
        return scanIdentifierOrKeyword(start);
    }

    // Numbers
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
            if (match('<')) return makeToken(TokenType::Shl, start, pos_);
            return makeToken(TokenType::Lt, start, pos_);
        case '>':
            if (match('=')) return makeToken(TokenType::Ge, start, pos_);
            if (match('>')) return makeToken(TokenType::Shr, start, pos_);
            return makeToken(TokenType::Gt, start, pos_);
        case '|':
            if (match('|')) return makeToken(TokenType::OrOr, start, pos_);
            return makeToken(TokenType::BitOr, start, pos_);
        case '&':
            if (match('&')) return makeToken(TokenType::AndAnd, start, pos_);
            return makeToken(TokenType::BitAnd, start, pos_);
        case '^': return makeToken(TokenType::BitXor, start, pos_);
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
    Token t = nextToken();
    pos_ = savedPos;
    line_ = savedLine;
    column_ = savedCol;
    return t;
}

Token Lexer::peekSecondToken() {
    size_t savedPos = pos_;
    int savedLine = line_;
    int savedCol = column_;
    nextToken();
    Token t = nextToken();
    pos_ = savedPos;
    line_ = savedLine;
    column_ = savedCol;
    return t;
}

} // namespace nz
