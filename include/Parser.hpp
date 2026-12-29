#pragma once
#include "Lexer.hpp"
#include "AST.hpp"
#include <vector>
#include <stdexcept>
#include <string>
#include <set>

namespace nz {

class ParseError : public std::runtime_error {
public:
    Token token;
    std::string message;     // the message alone (what() = "Parse error at L:C : message (near '...')")
    ParseError(const Token& t, const std::string& msg, const std::string& plain = "")
        : std::runtime_error(msg), token(t), message(plain.empty() ? msg : plain) {}
};

class Parser {
public:
    explicit Parser(Lexer& lexer);

    // Parse a whole compilation unit. Syntax errors are printed to stderr as
    // "file:line:col: error: message" (+ source line and caret); after an error the parser
    // resynchronises (statement / member / declaration level) so that several independent
    // errors are reported in one run. Returns nullptr if there was any error.
    std::unique_ptr<CompilationUnit> parseCompilationUnit(const std::string& filename = "");

    int errorCount() const { return errorCount_; }

    // For testing individual pieces
    ExprPtr parseExpression();
    bool atEnd() const { return current_.type == TokenType::Eof; }
    StmtPtr parseStatement();
    bool startsDeclaration();          // Ident-led: `Type name`, `Type[] name`, `Generic<T> name`
    bool isTopLevelStatementStart();   // top level: statement of the program (not a declaration)

private:
    Lexer& lexer_;
    Token current_;
    Token previous_;

    // Error recovery (only active inside parseCompilationUnit)
    bool recover_ = false;
    int depth_ = 0;                 // number of '{' consumed and not yet closed
    int paren_ = 0;                 // number of '(' consumed and not yet closed
    int errorCount_ = 0;
    // Bounds recursive descent so that hostile input is a syntax error, not a stack overflow.
    static constexpr int kMaxNesting = 512;
    int nesting_ = 0;
    struct NestingGuard {
        int& n;
        explicit NestingGuard(Parser& p) : n(p.nesting_) {
            if (n >= kMaxNesting) p.error(p.current_, "code is nested too deeply");
            ++n;
        }
        ~NestingGuard() { --n; }
    };
    bool tooManyErrors_ = false;
    std::set<std::string> reported_;
    void reportError(const ParseError& e);
    void recoverTo(int depth);      // skip to the end of the broken statement / member
    void recoverTopLevel();
    bool safeAdvance();             // advance(), reporting (not throwing) lexical errors

    // Helpers
    void advance();
    bool check(TokenType type) const;
    bool match(TokenType type);
    bool matchAny(std::initializer_list<TokenType> types);
    Token consume(TokenType type, const std::string& message);
    Token consumeTypeArgsClose(const std::string& message);   // '>' or the first half of '>>'
    [[noreturn]] void error(const Token& token, const std::string& message);
    void synchronize();
    Token consumeClosing(TokenType type, const Token& open, const std::string& what);
    static std::string describe(const Token& t);
    static bool isKeywordToken(TokenType t);
    Token endOf(const Token& t) const;               // position just after a token
    void checkForeignKeyword(const Token& t);        // var / final / new / async ... : not in .nz

    // Name convention checks
    void expectUppercaseStart(const Token& nameTok, const std::string& what);

    // Declarations
    DeclPtr parseDeclaration();
    DeclPtr parseImport();
    DeclPtr parsePackage();
    DeclPtr parseClassOrInterfaceOrStruct();
    DeclPtr parseEnum();
    DeclPtr parseFunction(bool isMethod = false, bool isStatic = false, bool isOverride = false);
    std::vector<Param> parseParameterList();
    Param parseParameter();

    // Statements
    StmtPtr parseBlock();
    StmtPtr parseArrowBody(const Type& returnType);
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
    std::vector<std::string> parseTypeParamList();

    // Utilities
    bool isTypeKeyword(TokenType t) const;
};

} // namespace nz
