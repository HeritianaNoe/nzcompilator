#include "Lexer.hpp"
#include <cctype>
#include <cstring>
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

Lexer::Lexer(std::string_view source, int fileId) : source_(source), fileId_(fileId) {}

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
    Token t(type, source_.substr(start, end - start), tokenLine_, tokenColumn_, interp);
    t.file = fileId_;
    return t;
}

Token Lexer::errorToken(std::string_view msg, size_t /*start*/) const {
    Token t(TokenType::Error, msg, tokenLine_, tokenColumn_);
    t.file = fileId_;
    return t;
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
    // FA21h : hexadecimal literal that starts with a letter (needs at least one decimal digit,
    // so that names such as "beach" or "ah" stay identifiers)
    if (text.size() >= 3 && (text.back() == 'h' || text.back() == 'H')) {
        bool allHex = true, hasDigit = false;
        for (size_t k = 0; k + 1 < text.size(); ++k) {
            char ch = text[k];
            if (!std::isxdigit(static_cast<unsigned char>(ch))) { allHex = false; break; }
            if (std::isdigit(static_cast<unsigned char>(ch))) hasDigit = true;
        }
        if (allHex && hasDigit) {
            if (text.back() == 'H')
                return errorToken("Invalid literal '" + std::string(text) + "': the base suffix must be a lowercase 'h': write " +
                                  std::string(text.substr(0, text.size() - 1)) + "h", start);
            return makeToken(TokenType::IntLiteral, start, pos_);
        }
    }
    auto it = keywords_.find(text);
    if (it != keywords_.end()) {
        return makeToken(it->second, start, pos_);
    }
    return makeToken(TokenType::Ident, start, pos_);
}

Token Lexer::scanNumber(size_t start) {
    // Integer literals with a base suffix: 1010b  1234o  FA21h (see IntLiteral.hpp)
    {
        size_t j = pos_;
        while (j < source_.size() && (std::isalnum(static_cast<unsigned char>(source_[j])) || source_[j] == '_')) ++j;
        std::string run(source_.substr(start, j - start));
        const char last = run.back();
        auto allOf = [&](const std::string& body, const char* set) {
            if (body.empty()) return false;
            for (char ch : body) if (!std::strchr(set, ch)) return false;
            return true;
        };
        const std::string body = run.substr(0, run.size() - 1);
        if ((last == 'H' || last == 'B' || last == 'O') && run.size() >= 2) {
            auto okBody = [&](const char* set) { return allOf(body, set); };
            const bool valid = last == 'H' ? okBody("0123456789abcdefABCDEF")
                             : last == 'B' ? okBody("01") : okBody("01234567");
            if (valid && !(last == 'B' && allOf(body, "0123456789") && false)) {
                while (pos_ < j) advance();
                std::string fixed = body + char(std::tolower(static_cast<unsigned char>(last)));
                return errorToken("Invalid literal '" + run + "': the base suffix must be a lowercase letter "
                                  "(b = binary, o = octal, h = hexadecimal): write " + fixed, start);
            }
        }
        const char* dec = "0123456789";
        const char* hex = "0123456789abcdefABCDEF";
        const bool allDigits = allOf(run, dec);
        if (!allDigits && run.size() >= 2) {
            auto take = [&]() { while (pos_ < j) advance(); };
            if (last == 'h' || last == 'H') {
                if (allOf(body, hex)) { take(); return makeToken(TokenType::IntLiteral, start, pos_); }
                if (run.size() > 2 && (run[1] == 'x' || run[1] == 'X') && run[0] == '0') {
                    take();
                    return errorToken("Invalid number '" + run + "': hexadecimal literals are written with a suffix, "
                                      "e.g. " + run.substr(2) + "h (not 0x...)", start);
                }
                if (allOf(body, "0123456789abcdefABCDEFxXgGiIjJkKlLmMnNpPqQrRsStTuUvVwWyYzZ_")) {
                    // letters outside A-F : fall through to the generic error below
                }
            } else if (last == 'b' || last == 'B') {
                if (allOf(body, "01")) { take(); return makeToken(TokenType::IntLiteral, start, pos_); }
                if (allOf(body, dec)) {
                    take();
                    return errorToken("Invalid binary literal '" + run + "': only the digits 0 and 1 are allowed before 'b'", start);
                }
            } else if (last == 'o' || last == 'O') {
                if (allOf(body, "01234567")) { take(); return makeToken(TokenType::IntLiteral, start, pos_); }
                if (allOf(body, dec)) {
                    take();
                    return errorToken("Invalid octal literal '" + run + "': only the digits 0-7 are allowed before 'o'", start);
                }
            }
            if (run.size() > 2 && run[0] == '0' && (run[1] == 'x' || run[1] == 'X')) {
                take();
                return errorToken("Invalid number '" + run + "': hexadecimal literals are written with a suffix, "
                                  "e.g. " + run.substr(2) + "h (not 0x...)", start);
            }
        }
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
            return errorToken("Invalid exponent in number: expected at least one digit after 'e' (e.g. 1.5e3)", start);
        }
    }

    // `12abc`, `3.5f`, `10px` : a number glued to letters is almost always a typo.
    if (std::isalpha(static_cast<unsigned char>(peek())) || peek() == '_') {
        while (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_') advance();
        return errorToken("Invalid number '" + std::string(source_.substr(start, pos_ - start)) +
                          "': a number cannot be followed directly by letters (no suffixes such as 'f' or 'L' in .nz)", start);
    }

    return makeToken(isDouble ? TokenType::DoubleLiteral : TokenType::IntLiteral, start, pos_);
}

Token Lexer::scanString(size_t start, char quote) {
    // Opening quote (" or ') already consumed
    bool hasInterp = false;
    while (peek() != quote && peek() != '\0' && peek() != '\n') {
        if (peek() == '\\') {
            advance(); // skip escape
            if (peek() != '\0' && peek() != '\n') advance();
            continue;
        }
        if (peek() == '{') {
            hasInterp = true;
            // We only mark the string; the parser will later split interpolations.
        }
        advance();
    }

    if (peek() != quote) {
        // A string must end on the line where it starts: this also stops one forgotten quote from
        // swallowing the rest of the file and producing a flood of unrelated errors.
        return errorToken(std::string("Unterminated string literal: missing closing ") + quote +
                          " (a string must end on the same line it starts)", start);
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

    // Typographic quotes (copy-pasted from a document): E2 80 9C/9D/98/99
    if (static_cast<unsigned char>(c) == 0xE2 && static_cast<unsigned char>(peek()) == 0x80) {
        unsigned char k = static_cast<unsigned char>(peek(1));
        if (k == 0x9C || k == 0x9D || k == 0x98 || k == 0x99) {
            advance(); advance();
            return errorToken("Unexpected typographic (curly) quote: use straight quotes \" or '", start);
        }
    }
    if (static_cast<unsigned char>(c) >= 0x80) {
        while ((static_cast<unsigned char>(peek()) & 0xC0) == 0x80) advance();   // whole UTF-8 sequence
        return errorToken("Unexpected character '" + std::string(source_.substr(start, pos_ - start)) +
                          "': only ASCII letters, digits and '_' are allowed in code (non-ASCII text belongs inside strings)", start);
    }
    switch (c) {
        case '#': return errorToken("Unexpected character '#': comments start with '//' or '/* ... */'", start);
        case '`': return errorToken("Unexpected character '`': strings use \"...\" or '...' (with {expr} for interpolation)", start);
        case '$': return errorToken("Unexpected character '$': interpolation is written {expr} inside a string, without '$'", start);
        case '@': return errorToken("Unexpected character '@': annotations do not exist in .nz", start);
        case '\\': return errorToken("Unexpected character '\\': a backslash is only valid inside a string", start);
        default: break;
    }
    if (static_cast<unsigned char>(c) < 0x20)
        return errorToken("Unexpected control character (code " + std::to_string(static_cast<int>(c)) + ")", start);
    return errorToken(std::string("Unexpected character '") + c + "'", start);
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

Token Lexer::peekAhead(size_t n) {
    size_t savedPos = pos_;
    int savedLine = line_, savedCol = column_, savedTL = tokenLine_, savedTC = tokenColumn_;
    bool savedComment = unterminatedComment_;
    Token t;
    for (size_t i = 0; i <= n; ++i) {
        t = nextToken();
        if (t.type == TokenType::Eof || t.type == TokenType::Error) break;
    }
    pos_ = savedPos; line_ = savedLine; column_ = savedCol;
    tokenLine_ = savedTL; tokenColumn_ = savedTC; unterminatedComment_ = savedComment;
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
