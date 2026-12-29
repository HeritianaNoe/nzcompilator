#pragma once
#include "Token.hpp"
#include <string>
#include <string_view>
#include <unordered_map>

namespace nz {

class Lexer {
public:
    explicit Lexer(std::string_view source, int fileId = 0);

    // Returns the next token (advances).
    Token nextToken();

    // Peek without consuming.
    Token peekToken();
    Token peekAhead(size_t n);   // n = 0: next token, 1: the one after, ...
    Token peekSecondToken();   // token after the next one (2-token lookahead)

    int fileId() const { return fileId_; }

    // Useful for error reporting
    int currentLine() const { return line_; }
    int currentColumn() const { return column_; }

private:
    std::string_view source_;
    size_t pos_ = 0;
    int line_ = 1;
    int column_ = 1;
    int tokenLine_ = 1;
    int tokenColumn_ = 1;
    bool unterminatedComment_ = false;
    int fileId_ = 0;

    // Keyword lookup
    static const std::unordered_map<std::string_view, TokenType> keywords_;

    char peek(size_t offset = 0) const;
    char advance();
    void skipWhitespaceAndComments();
    bool match(char expected);

    Token makeToken(TokenType type, size_t start, size_t end, bool interp = false) const;
    Token errorToken(std::string_view msg, size_t start) const;

    Token scanIdentifierOrKeyword(size_t start);
    Token scanNumber(size_t start);
    Token scanRawString(size_t start, char quote);       // r"""...""" / r'''...'''
    Token scanString(size_t start, char quote);          // handles "..." and detects {...}
};

} // namespace nz
