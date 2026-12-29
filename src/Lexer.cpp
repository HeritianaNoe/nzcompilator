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
    {"enum", TokenType::KwEnum},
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
    {"finally", TokenType::KwFinally},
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
    auto it = keywords_.find(text);
    if (it != keywords_.end()) {
        return makeToken(it->second, start, pos_);
    }
    return makeToken(TokenType::Ident, start, pos_);
}

Token Lexer::scanNumber(size_t start) {
    // Integer literals with a base prefix: 0xff  0b1010  0o377 (see IntLiteral.hpp)
    if (source_[start] == '0') {
        const char p = peek();
        const bool next = std::isalnum(static_cast<unsigned char>(peek(1))) || peek(1) == '_';
        // "0b" / "0o" alone may be an old suffix literal (0b, 0o): handled with the hint below
        if (p == 'x' || p == 'X' || ((p == 'b' || p == 'B' || p == 'o' || p == 'O') && next)) {
            advance();
            while (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_') advance();
            const std::string run(source_.substr(start, pos_ - start));
            if (std::isupper(static_cast<unsigned char>(p)))
                return errorToken("Invalid literal '" + run + "': the base prefix must be lowercase (0x, 0b, 0o)", start);
            const char* set = p == 'x' ? "0123456789abcdefABCDEF" : p == 'b' ? "01" : "01234567";
            const std::string body = run.substr(2);
            if (body.empty() || body.find_first_not_of(set) != std::string::npos) {
                const char* what = p == 'x' ? "hexadecimal (digits 0-9, a-f)"
                                 : p == 'b' ? "binary (digits 0 and 1)" : "octal (digits 0-7)";
                return errorToken("Invalid literal '" + run + "': expected " + what + " after '0" + p + "'", start);
            }
            return makeToken(TokenType::IntLiteral, start, pos_);
        }
    }

    // Old suffix syntax (FFh, 1010b, 377o): no longer accepted, say how to write it now.
    {
        size_t j = pos_;
        while (j < source_.size() && (std::isalnum(static_cast<unsigned char>(source_[j])) || source_[j] == '_')) ++j;
        const std::string run(source_.substr(start, j - start));
        const char last = static_cast<char>(std::tolower(static_cast<unsigned char>(run.back())));
        if (run.size() >= 2 && (last == 'h' || last == 'b' || last == 'o')) {
            const std::string body = run.substr(0, run.size() - 1);
            const char* set = last == 'h' ? "0123456789abcdefABCDEF" : last == 'b' ? "01" : "01234567";
            if (body.find_first_not_of(set) == std::string::npos) {
                while (pos_ < j) advance();
                const std::string prefix = last == 'h' ? "0x" : last == 'b' ? "0b" : "0o";
                return errorToken("Invalid literal '" + run + "': base suffixes are not supported, write " +
                                  prefix + body, start);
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

// Position just after the '}' closing the interpolation opened at `open`, or npos when `{` is
// plain text (JSON-like `{"`, `{'`, `{}`, or never closed on this line).
static size_t interpolationEnd(std::string_view s, size_t open) {
    size_t i = open + 1;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\\')) ++i;
    if (i >= s.size() || s[i] == '"' || s[i] == '\'' || s[i] == '}') return std::string_view::npos;
    int depth = 1;
    char inner = 0;  // quote of the nested string we are in, or 0
    for (i = open + 1; i < s.size() && s[i] != '\n' && s[i] != '\0'; ++i) {
        const char c = s[i];
        if (c == '\\' && i + 1 < s.size() && s[i + 1] != '\n') ++i;
        else if (inner) { if (c == inner) inner = 0; }
        else if (c == '"' || c == '\'') inner = c;
        else if (c == '{') ++depth;
        else if (c == '}' && --depth == 0) return i + 1;
    }
    return std::string_view::npos;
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
            // `{ages.get("Aina")}`: quotes inside {...} do not end the outer string.
            const size_t end = interpolationEnd(source_, pos_);
            if (end != std::string_view::npos) {
                while (pos_ < end) advance();
                continue;
            }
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

// r"""...""" : multi-line text kept exactly as written (no escapes, no {...} interpolation).
Token Lexer::scanRawString(size_t start, char quote) {
    advance(); advance(); advance();  // the three opening quotes
    // the line break right after the opening quotes is not part of the text
    if (peek() == '\r' && peek(1) == '\n') advance();
    if (peek() == '\n') advance();
    const size_t begin = pos_;
    while (pos_ < source_.size()) {
        if (peek() == quote && peek(1) == quote && peek(2) == quote) {
            const size_t end = pos_;
            advance(); advance(); advance();
            return makeToken(TokenType::RawStringLiteral, begin, end);
        }
        advance();
    }
    return errorToken(std::string("Unterminated raw string: missing closing ") + std::string(3, quote), start);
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
    if (c == '\0' && start >= source_.size()) return makeToken(TokenType::Eof, start, pos_);

    // Raw multi-line string: r""" ... """
    if (c == 'r' && (peek() == '"' || peek() == '\'') && peek(1) == peek() && peek(2) == peek()) {
        return scanRawString(start, peek());
    }

    // Identifiers / keywords
    if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
        return scanIdentifierOrKeyword(start);
    }

    // Numbers (decimal, 0x, 0b, 0o)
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
            if (match('>')) return makeToken(TokenType::FatArrow, start, pos_);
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
