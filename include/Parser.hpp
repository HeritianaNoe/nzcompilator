#pragma once
#include "Lexer.hpp"
#include "AST.hpp"
#include <vector>
#include <stdexcept>
#include <string>

namespace nz {

class ParseError : public std::runtime_error {
public:
    Token token;
    ParseError(const Token& t, const std::string& msg)
        : std::runtime_error(msg), token(t) {}
};

class Parser {
public:
    explicit Parser(Lexer& lexer);

    // Parse a whole compilation unit
    std::unique_ptr<CompilationUnit> parseCompilationUnit(const std::string& filename = "");

    // For testing individual pieces
    ExprPtr parseExpression();
    bool atEnd() const { return current_.type == TokenType::Eof; }
    StmtPtr parseStatement();

private:
    Lexer& lexer_;
    Token current_;
    Token previous_;

    // Helpers
    void advance();
    bool check(TokenType type) const;
    bool match(TokenType type);
    bool matchAny(std::initializer_list<TokenType> types);
    Token consume(TokenType type, const std::string& message);
    [[noreturn]] void error(const Token& token, const std::string& message);
    void synchronize();

    // Name convention checks
    void expectUppercaseStart(const Token& nameTok, const std::string& what);

    // Declarations
    DeclPtr parseDeclaration();
    DeclPtr parseImport();
    DeclPtr parsePackage();
    DeclPtr parseClassOrInterfaceOrStruct();
    DeclPtr parseFunction(bool isMethod = false, bool isStatic = false, bool isOverride = false);
    std::vector<Param> parseParameterList();
    Param parseParameter();

    // Statements
    StmtPtr parseBlock();
    StmtPtr parseVarDecl(bool isConst);
    StmtPtr parseIf();
    StmtPtr parseWhile();
    StmtPtr parseDoWhile();
    StmtPtr parseFor();
    StmtPtr parseSwitch();
    StmtPtr parseReturn();
    StmtPtr parseTry();
    StmtPtr parseThrow();

    // Expressions (Pratt / precedence climbing)
    ExprPtr parseExpr();
    ExprPtr parseAssignment();
    ExprPtr parseTernary();
    ExprPtr parseLogicalOr();
    ExprPtr parseLogicalAnd();
    ExprPtr parseBitwiseOr();
    ExprPtr parseBitwiseXor();
    ExprPtr parseBitwiseAnd();
    ExprPtr parseEquality();
    ExprPtr parseComparison();
    ExprPtr parseShift();
    ExprPtr parseTerm();
    ExprPtr parseFactor();
    ExprPtr parseUnary();
    ExprPtr parsePostfix();
    ExprPtr parsePrimary();

    // Type parsing
    Type parseType();

    // Utilities
    bool isTypeKeyword(TokenType t) const;
};

} // namespace nz
