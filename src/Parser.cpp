#include "Parser.hpp"
#include <iostream>
#include <cctype>

namespace nz {

Parser::Parser(Lexer& lexer) : lexer_(lexer) {
    advance(); // load first token
}

void Parser::advance() {
    previous_ = current_;
    current_ = lexer_.nextToken();
    if (current_.type == TokenType::Error) {
        error(current_, current_.lexeme);
    }
}

bool Parser::check(TokenType type) const {
    return current_.type == type;
}

bool Parser::match(TokenType type) {
    if (check(type)) {
        advance();
        return true;
    }
    return false;
}

bool Parser::matchAny(std::initializer_list<TokenType> types) {
    for (auto t : types) {
        if (check(t)) {
            advance();
            return true;
        }
    }
    return false;
}

Token Parser::consume(TokenType type, const std::string& message) {
    if (check(type)) {
        advance();
        return previous_;
    }
    error(current_, message);
}

void Parser::error(const Token& token, const std::string& message) {
    std::string msg = "Parse error at " + std::to_string(token.line) + ":" +
                      std::to_string(token.column) + " : " + message;
    if (token.type != TokenType::Eof && !token.lexeme.empty()) {
        msg += " (near '" + token.lexeme + "')";
    }
    throw ParseError(token, msg);
}

void Parser::synchronize() {
    advance();
    while (current_.type != TokenType::Eof) {
        if (previous_.type == TokenType::Semicolon) return;
        switch (current_.type) {
            case TokenType::KwClass:
            case TokenType::KwInterface:
            case TokenType::KwStruct:
            case TokenType::KwImport:
            case TokenType::KwPackage:
            case TokenType::KwIf:
            case TokenType::KwFor:
            case TokenType::KwWhile:
            case TokenType::KwDo:
            case TokenType::KwBreak:
            case TokenType::KwContinue:
            case TokenType::KwTry:
            case TokenType::KwThrow:
            case TokenType::KwReturn:
            case TokenType::KwVoid:
            case TokenType::KwInt:
            case TokenType::KwBool:
            case TokenType::KwDouble:
            case TokenType::KwString:
            case TokenType::KwConst:
                return;
            default:
                break;
        }
        advance();
    }
}

void Parser::expectUppercaseStart(const Token& nameTok, const std::string& what) {
    if (nameTok.lexeme.empty() || !std::isupper(static_cast<unsigned char>(nameTok.lexeme[0]))) {
        error(nameTok, what + " name must start with an uppercase letter");
    }
}

// ------------------------------------------------------------
// Compilation Unit
// ------------------------------------------------------------
std::unique_ptr<CompilationUnit> Parser::parseCompilationUnit(const std::string& filename) {
    auto unit = std::make_unique<CompilationUnit>();
    unit->filename = filename;

    bool hadError = false;
    while (!check(TokenType::Eof)) {
        try {
            unit->declarations.push_back(parseDeclaration());
        } catch (const ParseError& e) {
            std::cerr << e.what() << "\n";
            hadError = true;
            synchronize();
        }
    }
    // Any syntax error (e.g. the forbidden `int[] a = {};`) stops the compilation.
    if (hadError) return nullptr;
    return unit;
}

// ------------------------------------------------------------
// Declarations
// ------------------------------------------------------------
DeclPtr Parser::parseDeclaration() {
    if (match(TokenType::KwImport)) {
        return parseImport();
    }
    if (match(TokenType::KwPackage)) {
        return parsePackage();
    }
    if (check(TokenType::KwClass) || check(TokenType::KwInterface) ||
        check(TokenType::KwStruct) || check(TokenType::KwAbstract)) {
        return parseClassOrInterfaceOrStruct();
    }

    // Function or variable at top level? For now treat as function / main
    bool isStatic = match(TokenType::KwStatic);
    if (match(TokenType::KwConst)) {
        StmtPtr v = parseVarDecl(true);
        Token loc = v->location;
        return std::make_unique<GlobalDecl>(loc, std::unique_ptr<VarDeclStmt>(static_cast<VarDeclStmt*>(v.release())));
    }

    // Look ahead for type + name + '(' → function
    // Simplified: if we see a type keyword or Ident followed later by '(', treat as function
    if (isTypeKeyword(current_.type) || check(TokenType::Ident) || check(TokenType::KwVoid)) {
        Type retType = parseType();
        Token nameTok = consume(TokenType::Ident, "Expected function or variable name");

        if (check(TokenType::LParen)) {
            // Function
            auto params = parseParameterList();
            StmtPtr body = nullptr;
            bool isExprBody = false;

            if (match(TokenType::Arrow)) {
                // expression-bodied
                isExprBody = true;
                auto expr = parseExpr();
                consume(TokenType::Semicolon, "Expected ';' after expression-bodied function");
                auto ret = std::make_unique<ReturnStmt>(previous_, std::move(expr));
                auto block = std::make_unique<BlockStmt>(previous_, std::vector<StmtPtr>{});
                block->statements.push_back(std::move(ret));
                body = std::move(block);
            } else {
                body = parseBlock();
            }

            auto fn = std::make_unique<FunctionDecl>(nameTok, std::move(retType), nameTok.lexeme,
                                                     std::move(params), std::move(body));
            fn->isStatic = isStatic;
            fn->isExpressionBody = isExprBody;
            return fn;
        } else {
            // Global variable
            ExprPtr init = nullptr;
            if (match(TokenType::Assign)) init = parseExpr();
            consume(TokenType::Semicolon, "Expected ';' after variable declaration");
            return std::make_unique<GlobalDecl>(nameTok, std::make_unique<VarDeclStmt>(
                nameTok, false, std::move(retType), nameTok.lexeme, std::move(init)));
        }
    }

    error(current_, "Expected declaration (import, class, interface, struct or function)");
}

DeclPtr Parser::parseImport() {
    // Two forms:
    //   import "path/to/file.nz";
    //   import nz.math;          (package style → resolved later)
    if (check(TokenType::StringLiteral)) {
        Token pathTok = consume(TokenType::StringLiteral, "Expected string path after 'import'");
        consume(TokenType::Semicolon, "Expected ';' after import");
        return std::make_unique<ImportDecl>(pathTok, pathTok.lexeme, false);
    }
    // Dotted package name: ident (. ident)*
    Token first = consume(TokenType::Ident, "Expected package name or string path after 'import'");
    std::string name = first.lexeme;
    while (match(TokenType::Dot)) {
        Token part = consume(TokenType::Ident, "Expected identifier after '.' in package import");
        name += "." + part.lexeme;
    }
    consume(TokenType::Semicolon, "Expected ';' after import");
    return std::make_unique<ImportDecl>(first, name, true);
}

DeclPtr Parser::parsePackage() {
    // package nz.math;
    Token first = consume(TokenType::Ident, "Expected package name after 'package'");
    std::string name = first.lexeme;
    while (match(TokenType::Dot)) {
        Token part = consume(TokenType::Ident, "Expected identifier after '.' in package name");
        name += "." + part.lexeme;
    }
    consume(TokenType::Semicolon, "Expected ';' after package declaration");
    return std::make_unique<PackageDecl>(first, name);
}

DeclPtr Parser::parseClassOrInterfaceOrStruct() {
    bool isAbstract = match(TokenType::KwAbstract);

    if (match(TokenType::KwClass)) {
        Token nameTok = consume(TokenType::Ident, "Expected class name");
        expectUppercaseStart(nameTok, "Class");

        auto cls = std::make_unique<ClassDecl>(nameTok, nameTok.lexeme);
        cls->isAbstract = isAbstract;

        if (match(TokenType::KwExtends)) {
            Token base = consume(TokenType::Ident, "Expected base class name");
            cls->baseClass = base.lexeme;
        }
        if (match(TokenType::KwImplements)) {
            do {
                Token iface = consume(TokenType::Ident, "Expected interface name");
                cls->interfaces.push_back(iface.lexeme);
            } while (match(TokenType::Comma));
        }

        consume(TokenType::LBrace, "Expected '{' before class body");

        while (!check(TokenType::RBrace) && !check(TokenType::Eof)) {
            // Access modifiers (optional, default Protected). Only meaningful inside class.
            AccessLevel access = AccessLevel::Protected;
            if (match(TokenType::KwPublic)) access = AccessLevel::Public;
            else if (match(TokenType::KwPrivate)) access = AccessLevel::Private;
            else if (match(TokenType::KwProtected)) access = AccessLevel::Protected;

            bool isStatic = match(TokenType::KwStatic);
            bool isOverride = match(TokenType::KwOverride);
            bool isConst = match(TokenType::KwConst);

            // Constructor?  ClassName ( ... )  – constructors default to Public
            if (check(TokenType::Ident) && current_.lexeme == cls->name && lexer_.peekToken().type == TokenType::LParen) {
                Token ctorName = consume(TokenType::Ident, "");
                auto params = parseParameterList();
                auto body = parseBlock();
                auto ctor = std::make_unique<ConstructorDecl>(ctorName, cls->name, std::move(params), std::move(body));
                ctor->access = access;   // allow explicit public/private/protected on ctor
                cls->members.push_back(std::move(ctor));
                continue;
            }

            // Method or field
            Type t = parseType();
            Token nameTok = consume(TokenType::Ident, "Expected member name");

            if (check(TokenType::LParen) || check(TokenType::Arrow)) {
                // Method
                std::vector<Param> params;
                if (check(TokenType::LParen)) {
                    params = parseParameterList();
                }
                StmtPtr body = nullptr;
                bool isExprBody = false;

                if (match(TokenType::Arrow)) {
                    isExprBody = true;
                    auto expr = parseExpr();
                    consume(TokenType::Semicolon, "Expected ';' after expression-bodied method");
                    auto ret = std::make_unique<ReturnStmt>(previous_, std::move(expr));
                    auto block = std::make_unique<BlockStmt>(previous_, std::vector<StmtPtr>{});
                    block->statements.push_back(std::move(ret));
                    body = std::move(block);
                } else if (check(TokenType::LBrace)) {
                    body = parseBlock();
                } else {
                    // abstract / interface style – just signature
                    consume(TokenType::Semicolon, "Expected ';' after method signature");
                }

                auto method = std::make_unique<FunctionDecl>(nameTok, std::move(t), nameTok.lexeme,
                                                             std::move(params), std::move(body));
                method->isStatic = isStatic;
                method->isOverride = isOverride;
                method->isExpressionBody = isExprBody;
                method->access = access;
                method->kind = DeclKind::Method;
                cls->members.push_back(std::move(method));
            } else {
                // Field
                ExprPtr init = nullptr;
                if (match(TokenType::Assign)) {
                    init = parseExpr();
                }
                consume(TokenType::Semicolon, "Expected ';' after field");
                auto field = std::make_unique<FieldDecl>(nameTok, std::move(t), nameTok.lexeme, std::move(init));
                field->isStatic = isStatic;
                field->isConst = isConst;
                field->access = access;
                cls->members.push_back(std::move(field));
            }
        }

        consume(TokenType::RBrace, "Expected '}' after class body");
        return cls;
    }

    if (match(TokenType::KwInterface)) {
        Token nameTok = consume(TokenType::Ident, "Expected interface name");
        expectUppercaseStart(nameTok, "Interface");
        auto iface = std::make_unique<InterfaceDecl>(nameTok, nameTok.lexeme);

        consume(TokenType::LBrace, "Expected '{' before interface body");
        while (!check(TokenType::RBrace) && !check(TokenType::Eof)) {
            Type t = parseType();
            Token nameTok2 = consume(TokenType::Ident, "Expected method name");
            auto params = parseParameterList();
            consume(TokenType::Semicolon, "Expected ';' after interface method");
            auto method = std::make_unique<FunctionDecl>(nameTok2, std::move(t), nameTok2.lexeme,
                                                         std::move(params), nullptr);
            method->kind = DeclKind::Method;
            iface->members.push_back(std::move(method));
        }
        consume(TokenType::RBrace, "Expected '}' after interface body");
        return iface;
    }

    if (match(TokenType::KwStruct)) {
        Token nameTok = consume(TokenType::Ident, "Expected struct name");
        // Struct names can be lowercase or uppercase – no strict rule in original prompt
        auto strct = std::make_unique<StructDecl>(nameTok, nameTok.lexeme);

        consume(TokenType::LBrace, "Expected '{' before struct body");
        while (!check(TokenType::RBrace) && !check(TokenType::Eof)) {
            Type t = parseType();
            Token fname = consume(TokenType::Ident, "Expected field name");
            ExprPtr init = nullptr;
            if (match(TokenType::Assign)) init = parseExpr();
            consume(TokenType::Semicolon, "Expected ';' after struct field");
            auto field = std::make_unique<FieldDecl>(fname, std::move(t), fname.lexeme, std::move(init));
            strct->members.push_back(std::move(field));
        }
        consume(TokenType::RBrace, "Expected '}' after struct body");
        return strct;
    }

    error(current_, "Expected class, interface or struct");
}

std::vector<Param> Parser::parseParameterList() {
    consume(TokenType::LParen, "Expected '('");
    std::vector<Param> params;
    if (!check(TokenType::RParen)) {
        do {
            params.push_back(parseParameter());
        } while (match(TokenType::Comma));
    }
    consume(TokenType::RParen, "Expected ')' after parameters");
    return params;
}

Param Parser::parseParameter() {
    Type t = parseType();
    Token name = consume(TokenType::Ident, "Expected parameter name");
    std::shared_ptr<Expr> def = nullptr;
    if (match(TokenType::Assign)) {
        def = std::shared_ptr<Expr>(parseExpr().release());
    }
    return Param{std::move(t), name.lexeme, std::move(def)};
}

// ------------------------------------------------------------
// Statements
// ------------------------------------------------------------
StmtPtr Parser::parseStatement() {
    if (match(TokenType::KwIf))      return parseIf();
    if (match(TokenType::KwWhile))   return parseWhile();
    if (match(TokenType::KwDo))      return parseDoWhile();
    if (match(TokenType::KwFor))     return parseFor();
    if (match(TokenType::KwSwitch))  return parseSwitch();
    if (match(TokenType::KwReturn))   return parseReturn();
    if (match(TokenType::KwBreak)) {
        Token loc = previous_;
        consume(TokenType::Semicolon, "Expected ';' after break");
        return std::make_unique<BreakStmt>(loc);
    }
    if (match(TokenType::KwContinue)) {
        Token loc = previous_;
        consume(TokenType::Semicolon, "Expected ';' after continue");
        return std::make_unique<ContinueStmt>(loc);
    }
    if (match(TokenType::KwTry))     return parseTry();
    if (match(TokenType::KwThrow))   return parseThrow();
    if (match(TokenType::KwConst))    return parseVarDecl(true);

    // Variable declaration: type name ...  (built-in or user-defined type)
    // Heuristic: type-keyword  OR  Ident followed by another Ident (or Ident[])
    if (isTypeKeyword(current_.type)) {
        return parseVarDecl(false);
    }
    if (check(TokenType::Ident)) {
        // Look ahead: Ident Ident  or  Ident [ ] Ident  → declaration
        // (`nums[0] = 1;` is an index expression, not a declaration: only `Ident [ ]` is a type)
        Token next = lexer_.peekToken();
        if (next.type == TokenType::Ident ||
            (next.type == TokenType::LBracket && lexer_.peekSecondToken().type == TokenType::RBracket)) {
            return parseVarDecl(false);
        }
    }

    if (check(TokenType::LBrace))    return parseBlock();

    // Expression statement
    auto expr = parseExpr();
    consume(TokenType::Semicolon, "Expected ';' after expression");
    return std::make_unique<ExprStmt>(previous_, std::move(expr));
}

StmtPtr Parser::parseBlock() {
    Token lbrace = consume(TokenType::LBrace, "Expected '{'");
    std::vector<StmtPtr> stmts;
    while (!check(TokenType::RBrace) && !check(TokenType::Eof)) {
        stmts.push_back(parseStatement());
    }
    consume(TokenType::RBrace, "Expected '}' after block");
    return std::make_unique<BlockStmt>(lbrace, std::move(stmts));
}

StmtPtr Parser::parseVarDecl(bool isConst) {
    Type t;   // `const name = expr;` : type inferred (Unknown here)
    if (!(isConst && check(TokenType::Ident) && lexer_.peekToken().type == TokenType::Assign))
        t = parseType();
    Token name = consume(TokenType::Ident, "Expected variable name");
    ExprPtr init = nullptr;
    if (match(TokenType::Assign)) {
        init = parseExpr();
    }
    consume(TokenType::Semicolon, "Expected ';' after variable declaration");
    return std::make_unique<VarDeclStmt>(name, isConst, std::move(t), name.lexeme, std::move(init));
}

StmtPtr Parser::parseIf() {
    Token ifTok = previous_;
    consume(TokenType::LParen, "Expected '(' after 'if'");
    auto cond = parseExpr();
    consume(TokenType::RParen, "Expected ')' after condition");
    auto thenB = parseStatement();
    StmtPtr elseB = nullptr;
    if (match(TokenType::KwElse)) {
        elseB = parseStatement();
    }
    return std::make_unique<IfStmt>(ifTok, std::move(cond), std::move(thenB), std::move(elseB));
}

StmtPtr Parser::parseWhile() {
    Token whileTok = previous_;
    consume(TokenType::LParen, "Expected '(' after 'while'");
    auto cond = parseExpr();
    consume(TokenType::RParen, "Expected ')' after condition");
    auto body = parseStatement();
    return std::make_unique<WhileStmt>(whileTok, std::move(cond), std::move(body));
}

StmtPtr Parser::parseDoWhile() {
    Token doTok = previous_;
    auto body = parseStatement();
    consume(TokenType::KwWhile, "Expected 'while' after do body");
    consume(TokenType::LParen, "Expected '(' after 'while'");
    auto cond = parseExpr();
    consume(TokenType::RParen, "Expected ')' after condition");
    consume(TokenType::Semicolon, "Expected ';' after do-while");
    return std::make_unique<DoWhileStmt>(doTok, std::move(body), std::move(cond));
}

StmtPtr Parser::parseFor() {
    Token forTok = previous_;
    consume(TokenType::LParen, "Expected '(' after 'for'");

    // Enhanced for-each: for (Type name : collection) body
    // Detected when a type + identifier is followed by ':' (not ';').
    bool looksLikeForEach = false;
    if (isTypeKeyword(current_.type) || check(TokenType::Ident)) {
        Token t1 = current_;
        Token t2 = lexer_.peekToken();
        Token t3 = lexer_.peekSecondToken();
        // Type name :
        if (isTypeKeyword(t1.type) && t2.type == TokenType::Ident && t3.type == TokenType::Colon)
            looksLikeForEach = true;
        // Type[] name :
        if (isTypeKeyword(t1.type) && t2.type == TokenType::LBracket &&
            lexer_.peekSecondToken().type == TokenType::RBracket) {
            // Need 3-token lookahead beyond; approximate via later check after partial parse is hard.
            // Fall through to classic path unless simple Type name :
        }
        // ClassName name :
        if (t1.type == TokenType::Ident && t2.type == TokenType::Ident && t3.type == TokenType::Colon)
            looksLikeForEach = true;
    }

    if (looksLikeForEach) {
        Type elemType = parseType();
        Token nameTok = consume(TokenType::Ident, "Expected variable name in for-each");
        consume(TokenType::Colon, "Expected ':' in for-each (for (Type name : collection))");
        ExprPtr collection = parseExpr();
        consume(TokenType::RParen, "Expected ')' after for-each collection");
        auto body = parseStatement();

        // Desugar to:
        // {
        //   auto __nz_fe_arr = collection;
        //   for (int __nz_fe_i = 0; __nz_fe_i < __nz_fe_arr.length; __nz_fe_i++) {
        //     Type name = __nz_fe_arr[__nz_fe_i];
        //     body
        //   }
        // }
        static int feCounter = 0;
        ++feCounter;
        std::string arrName = "__nz_fe_arr_" + std::to_string(feCounter);
        std::string idxName = "__nz_fe_i_" + std::to_string(feCounter);

        // const/var __nz_fe_arr = collection;
        auto arrDecl = std::make_unique<VarDeclStmt>(
            forTok, /*isConst*/ true, Type(TypeKind::Unknown), arrName,
            std::move(collection));

        // int __nz_fe_i = 0;
        auto zeroLit = std::make_unique<LiteralExpr>(forTok, LiteralExpr::LitKind::Int, "0");
        auto idxInit = std::make_unique<VarDeclStmt>(
            forTok, false, Type(TypeKind::Int), idxName, std::move(zeroLit));

        // __nz_fe_i < __nz_fe_arr.length
        auto idxIdent = std::make_unique<IdentExpr>(forTok, idxName);
        auto arrIdentForLen = std::make_unique<IdentExpr>(forTok, arrName);
        auto lenMember = std::make_unique<MemberExpr>(forTok, std::move(arrIdentForLen), "length");
        auto cond = std::make_unique<BinaryExpr>(
            forTok, TokenType::Lt, std::move(idxIdent), std::move(lenMember));

        // __nz_fe_i++
        auto idxIdentIncr = std::make_unique<IdentExpr>(forTok, idxName);
        auto incr = std::make_unique<UnaryExpr>(forTok, TokenType::PlusPlus, std::move(idxIdentIncr));
        incr->postfix = true;

        // Type name = __nz_fe_arr[__nz_fe_i];
        auto arrIdentIdx = std::make_unique<IdentExpr>(forTok, arrName);
        auto idxIdentSub = std::make_unique<IdentExpr>(forTok, idxName);
        auto indexExpr = std::make_unique<IndexExpr>(forTok, std::move(arrIdentIdx), std::move(idxIdentSub));
        auto elemDecl = std::make_unique<VarDeclStmt>(
            nameTok, false, elemType, nameTok.lexeme, std::move(indexExpr));

        // body block: { elemDecl; original body }
        std::vector<StmtPtr> innerStmts;
        innerStmts.push_back(std::move(elemDecl));
        if (body->kind == StmtKind::Block) {
            auto* blk = static_cast<BlockStmt*>(body.get());
            for (auto& s : blk->statements) innerStmts.push_back(std::move(s));
        } else {
            innerStmts.push_back(std::move(body));
        }
        auto innerBody = std::make_unique<BlockStmt>(forTok, std::move(innerStmts));

        auto forLoop = std::make_unique<ForStmt>(
            forTok, std::move(idxInit), std::move(cond), std::move(incr), std::move(innerBody));

        std::vector<StmtPtr> outerStmts;
        outerStmts.push_back(std::move(arrDecl));
        outerStmts.push_back(std::move(forLoop));
        return std::make_unique<BlockStmt>(forTok, std::move(outerStmts));
    }

    StmtPtr init = nullptr;
    if (!check(TokenType::Semicolon)) {
        if (check(TokenType::KwConst) || isTypeKeyword(current_.type) ||
            (check(TokenType::Ident) && (lexer_.peekToken().type == TokenType::Ident ||
                                         (lexer_.peekToken().type == TokenType::LBracket &&
                                          lexer_.peekSecondToken().type == TokenType::RBracket)))) {
            bool isConst = match(TokenType::KwConst);
            init = parseVarDecl(isConst);
            // parseVarDecl already consumed ';'
        } else {
            auto e = parseExpr();
            consume(TokenType::Semicolon, "Expected ';' after for initializer");
            init = std::make_unique<ExprStmt>(previous_, std::move(e));
        }
    } else {
        advance(); // ;
    }

    ExprPtr cond = nullptr;
    if (!check(TokenType::Semicolon)) {
        cond = parseExpr();
    }
    consume(TokenType::Semicolon, "Expected ';' after for condition");

    ExprPtr incr = nullptr;
    if (!check(TokenType::RParen)) {
        incr = parseExpr();
    }
    consume(TokenType::RParen, "Expected ')' after for clauses");

    auto body = parseStatement();
    return std::make_unique<ForStmt>(forTok, std::move(init), std::move(cond), std::move(incr), std::move(body));
}

StmtPtr Parser::parseSwitch() {
    Token swTok = previous_;
    consume(TokenType::LParen, "Expected '(' after 'switch'");
    auto cond = parseExpr();
    consume(TokenType::RParen, "Expected ')' after switch condition");
    consume(TokenType::LBrace, "Expected '{' after switch");

    std::vector<SwitchCase> cases;
    while (!check(TokenType::RBrace) && !check(TokenType::Eof)) {
        SwitchCase c;
        if (match(TokenType::KwCase)) {
            c.value = parseExpr();
            consume(TokenType::Colon, "Expected ':' after case value");
        } else if (match(TokenType::Ident) && previous_.lexeme == "default") {
            // simple support for "default"
            consume(TokenType::Colon, "Expected ':' after default");
            c.value = nullptr;
        } else {
            error(current_, "Expected 'case' or 'default'");
        }
        while (!check(TokenType::KwCase) && !check(TokenType::RBrace) &&
               !(check(TokenType::Ident) && current_.lexeme == "default") &&
               !check(TokenType::Eof)) {
            c.body.push_back(parseStatement());
        }
        cases.push_back(std::move(c));
    }
    consume(TokenType::RBrace, "Expected '}' after switch");
    return std::make_unique<SwitchStmt>(swTok, std::move(cond), std::move(cases));
}

StmtPtr Parser::parseReturn() {
    Token retTok = previous_;
    ExprPtr val = nullptr;
    if (!check(TokenType::Semicolon)) {
        val = parseExpr();
    }
    consume(TokenType::Semicolon, "Expected ';' after return");
    return std::make_unique<ReturnStmt>(retTok, std::move(val));
}

StmtPtr Parser::parseTry() {
    Token tryTok = previous_;
    auto body = parseBlock();
    consume(TokenType::KwCatch, "Expected 'catch' after try block");
    consume(TokenType::LParen, "Expected '(' after catch");
    // catch (string name)  or  catch (name)  → string by default
    Type catchType(TypeKind::String);
    if (isTypeKeyword(current_.type) ||
        (check(TokenType::Ident) && std::isupper(static_cast<unsigned char>(current_.lexeme[0])))) {
        // might be type then name
        Token next = lexer_.peekToken();
        if (next.type == TokenType::Ident) {
            catchType = parseType();
        }
    }
    Token nameTok = consume(TokenType::Ident, "Expected catch variable name");
    consume(TokenType::RParen, "Expected ')' after catch parameter");
    auto catchBody = parseBlock();
    return std::make_unique<TryStmt>(tryTok, std::move(body), std::move(catchType),
                                     nameTok.lexeme, std::move(catchBody));
}

StmtPtr Parser::parseThrow() {
    Token throwTok = previous_;
    auto val = parseExpr();
    consume(TokenType::Semicolon, "Expected ';' after throw");
    return std::make_unique<ThrowStmt>(throwTok, std::move(val));
}

// ------------------------------------------------------------
// Expressions – precedence climbing
// ------------------------------------------------------------
ExprPtr Parser::parseExpression() { return parseExpr(); }

ExprPtr Parser::parseExpr() { return parseAssignment(); }

ExprPtr Parser::parseAssignment() {
    auto expr = parseTernary();

    if (match(TokenType::Assign) || match(TokenType::PlusEq) || match(TokenType::MinusEq) ||
        match(TokenType::StarEq) || match(TokenType::SlashEq) || match(TokenType::PercentEq) ||
        match(TokenType::BitOrEq) || match(TokenType::BitAndEq) || match(TokenType::BitXorEq) ||
        match(TokenType::ShlEq) || match(TokenType::ShrEq)) {
        Token op = previous_;
        auto value = parseAssignment();
        // Compound assigns are desugared in SemanticAnalyzer / Codegen
        return std::make_unique<AssignExpr>(op, std::move(expr), std::move(value));
    }
    return expr;
}

ExprPtr Parser::parseTernary() {
    auto expr = parseLogicalOr();
    if (match(TokenType::Question)) {
        Token q = previous_;
        auto thenE = parseExpr();
        consume(TokenType::Colon, "Expected ':' in ternary expression");
        auto elseE = parseTernary();
        return std::make_unique<TernaryExpr>(q, std::move(expr), std::move(thenE), std::move(elseE));
    }
    return expr;
}

ExprPtr Parser::parseLogicalOr() {
    auto expr = parseLogicalAnd();
    while (match(TokenType::OrOr)) {
        Token op = previous_;
        auto right = parseLogicalAnd();
        expr = std::make_unique<BinaryExpr>(op, op.type, std::move(expr), std::move(right));
    }
    return expr;
}

ExprPtr Parser::parseLogicalAnd() {
    auto expr = parseBitwiseOr();
    while (match(TokenType::AndAnd)) {
        Token op = previous_;
        auto right = parseBitwiseOr();
        expr = std::make_unique<BinaryExpr>(op, op.type, std::move(expr), std::move(right));
    }
    return expr;
}

ExprPtr Parser::parseBitwiseOr() {
    auto expr = parseBitwiseXor();
    while (match(TokenType::BitOr)) {
        Token op = previous_;
        auto right = parseBitwiseXor();
        expr = std::make_unique<BinaryExpr>(op, op.type, std::move(expr), std::move(right));
    }
    return expr;
}

ExprPtr Parser::parseBitwiseXor() {
    auto expr = parseBitwiseAnd();
    while (match(TokenType::BitXor)) {
        Token op = previous_;
        auto right = parseBitwiseAnd();
        expr = std::make_unique<BinaryExpr>(op, op.type, std::move(expr), std::move(right));
    }
    return expr;
}

ExprPtr Parser::parseBitwiseAnd() {
    auto expr = parseEquality();
    while (match(TokenType::BitAnd)) {
        Token op = previous_;
        auto right = parseEquality();
        expr = std::make_unique<BinaryExpr>(op, op.type, std::move(expr), std::move(right));
    }
    return expr;
}

ExprPtr Parser::parseEquality() {
    auto expr = parseComparison();
    while (match(TokenType::EqEq) || match(TokenType::NotEq)) {
        Token op = previous_;
        auto right = parseComparison();
        expr = std::make_unique<BinaryExpr>(op, op.type, std::move(expr), std::move(right));
    }
    return expr;
}

ExprPtr Parser::parseComparison() {
    auto expr = parseShift();
    while (match(TokenType::Lt) || match(TokenType::Le) || match(TokenType::Gt) || match(TokenType::Ge)) {
        Token op = previous_;
        auto right = parseShift();
        expr = std::make_unique<BinaryExpr>(op, op.type, std::move(expr), std::move(right));
    }
    return expr;
}

ExprPtr Parser::parseShift() {
    auto expr = parseTerm();
    while (match(TokenType::Shl) || match(TokenType::Shr)) {
        Token op = previous_;
        auto right = parseTerm();
        expr = std::make_unique<BinaryExpr>(op, op.type, std::move(expr), std::move(right));
    }
    return expr;
}

ExprPtr Parser::parseTerm() {
    auto expr = parseFactor();
    while (match(TokenType::Plus) || match(TokenType::Minus)) {
        Token op = previous_;
        auto right = parseFactor();
        expr = std::make_unique<BinaryExpr>(op, op.type, std::move(expr), std::move(right));
    }
    return expr;
}

ExprPtr Parser::parseFactor() {
    auto expr = parseUnary();
    while (match(TokenType::Star) || match(TokenType::Slash) || match(TokenType::Percent)) {
        Token op = previous_;
        auto right = parseUnary();
        expr = std::make_unique<BinaryExpr>(op, op.type, std::move(expr), std::move(right));
    }
    return expr;
}

ExprPtr Parser::parseUnary() {
    if (match(TokenType::Not) || match(TokenType::Minus) || match(TokenType::BitNot) ||
        match(TokenType::PlusPlus) || match(TokenType::MinusMinus)) {
        Token op = previous_;
        auto operand = parseUnary();
        return std::make_unique<UnaryExpr>(op, op.type, std::move(operand));
    }
    return parsePostfix();
}

ExprPtr Parser::parsePostfix() {
    auto expr = parsePrimary();

    while (true) {
        if (match(TokenType::LParen)) {
            // Call
            std::vector<ExprPtr> args;
            if (!check(TokenType::RParen)) {
                do {
                    args.push_back(parseExpr());
                } while (match(TokenType::Comma));
            }
            Token rparen = consume(TokenType::RParen, "Expected ')' after arguments");
            expr = std::make_unique<CallExpr>(rparen, std::move(expr), std::move(args));
        } else if (match(TokenType::Dot)) {
            Token name = consume(TokenType::Ident, "Expected member name after '.'");
            expr = std::make_unique<MemberExpr>(name, std::move(expr), name.lexeme);
        } else if (match(TokenType::LBracket)) {
            auto index = parseExpr();
            Token rb = consume(TokenType::RBracket, "Expected ']' after index");
            expr = std::make_unique<IndexExpr>(rb, std::move(expr), std::move(index));
        } else if (match(TokenType::PlusPlus) || match(TokenType::MinusMinus)) {
            // postfix ++/--
            Token op = previous_;
            auto post = std::make_unique<UnaryExpr>(op, op.type, std::move(expr));
            post->postfix = true;
            expr = std::move(post);
        } else {
            break;
        }
    }
    return expr;
}

ExprPtr Parser::parsePrimary() {
    if (match(TokenType::IntLiteral)) {
        return std::make_unique<LiteralExpr>(previous_, LiteralExpr::LitKind::Int, previous_.lexeme);
    }
    if (match(TokenType::DoubleLiteral)) {
        return std::make_unique<LiteralExpr>(previous_, LiteralExpr::LitKind::Double, previous_.lexeme);
    }
    if (match(TokenType::StringLiteral)) {
        return std::make_unique<LiteralExpr>(previous_, LiteralExpr::LitKind::String,
                                             previous_.lexeme, previous_.hasInterpolation);
    }
    if (match(TokenType::KwTrue)) {
        return std::make_unique<LiteralExpr>(previous_, LiteralExpr::LitKind::Bool, "true");
    }
    if (match(TokenType::KwFalse)) {
        return std::make_unique<LiteralExpr>(previous_, LiteralExpr::LitKind::Bool, "false");
    }
    if (match(TokenType::KwNull)) {
        return std::make_unique<LiteralExpr>(previous_, LiteralExpr::LitKind::Null, "null");
    }
    if (match(TokenType::KwThis)) {
        return std::make_unique<ThisExpr>(previous_);
    }

    // Constructor call: Type(...)
    if (check(TokenType::Ident) && std::isupper(static_cast<unsigned char>(current_.lexeme[0]))) {
        // Heuristic: uppercase Ident → possible constructor call
        if (check(TokenType::Ident)) {
            Token typeName = consume(TokenType::Ident, "Expected type name");
            if (check(TokenType::LParen)) {
                std::vector<ExprPtr> args;
                consume(TokenType::LParen, "");
                if (!check(TokenType::RParen)) {
                    do {
                        args.push_back(parseExpr());
                    } while (match(TokenType::Comma));
                }
                consume(TokenType::RParen, "Expected ')' after constructor arguments");
                return std::make_unique<ConstructExpr>(typeName, typeName.lexeme, std::move(args));
            }
            // Not a call – just an identifier
            return std::make_unique<IdentExpr>(typeName, typeName.lexeme);
        }
    }

    if (match(TokenType::Ident)) {
        return std::make_unique<IdentExpr>(previous_, previous_.lexeme);
    }

    // Array literal: [ ... ]   (empty array: [])
    if (match(TokenType::LBracket)) {
        Token lbracket = previous_;
        std::vector<ExprPtr> elems;
        if (!check(TokenType::RBracket)) {
            do {
                if (check(TokenType::RBracket)) break;   // trailing comma
                elems.push_back(parseExpr());
            } while (match(TokenType::Comma));
        }
        consume(TokenType::RBracket, "Expected ']' after array literal");
        return std::make_unique<ArrayLiteralExpr>(lbracket, std::move(elems));
    }

    // Map literal: { key: value, ... }
    // '{}' / '{a, b}' is NOT an array literal in .nz: arrays use [].
    if (match(TokenType::LBrace)) {
        Token lbrace = previous_;
        if (check(TokenType::RBrace)) {
            error(lbrace, "Invalid initializer '{}': arrays use '[]' (e.g. int[] nums; nums = [];)");
        }

        auto first = parseExpr();
        if (!check(TokenType::Colon)) {
            error(lbrace, "Invalid initializer '{...}': arrays use '[...]'; '{' is only for map literals (key: value)");
        }
        consume(TokenType::Colon, "Expected ':' in map entry");

        std::vector<std::pair<ExprPtr, ExprPtr>> entries;
        auto value = parseExpr();
        entries.emplace_back(std::move(first), std::move(value));
        while (match(TokenType::Comma) || match(TokenType::Semicolon)) {
            if (check(TokenType::RBrace)) break;
            auto k = parseExpr();
            consume(TokenType::Colon, "Expected ':' in map entry");
            auto v = parseExpr();
            entries.emplace_back(std::move(k), std::move(v));
        }
        consume(TokenType::RBrace, "Expected '}' after map literal");
        return std::make_unique<MapLiteralExpr>(lbrace, std::move(entries));
    }

    if (match(TokenType::LParen)) {
        auto expr = parseExpr();
        consume(TokenType::RParen, "Expected ')' after expression");
        return expr;
    }

    error(current_, "Expected expression");
}

// ------------------------------------------------------------
// Type
// ------------------------------------------------------------
Type Parser::parseType() {
    Type t;
    if (match(TokenType::KwInt))         t.kind = TypeKind::Int;
    else if (match(TokenType::KwBool))   t.kind = TypeKind::Bool;
    else if (match(TokenType::KwDouble)) t.kind = TypeKind::Double;
    else if (match(TokenType::KwString)) t.kind = TypeKind::String;
    else if (match(TokenType::KwVoid))   t.kind = TypeKind::Void;
    else if (match(TokenType::Ident)) {
        t.kind = TypeKind::Class;   // or Struct / Interface – resolved later
        t.name = previous_.lexeme;
    } else {
        error(current_, "Expected type");
    }

    // Array: Type[]
    if (match(TokenType::LBracket)) {
        consume(TokenType::RBracket, "Expected ']' after array type");
        Type arr;
        arr.kind = TypeKind::Array;
        arr.element = std::make_shared<Type>(std::move(t));
        return arr;
    }
    return t;
}

bool Parser::isTypeKeyword(TokenType t) const {
    return t == TokenType::KwInt || t == TokenType::KwBool ||
           t == TokenType::KwDouble || t == TokenType::KwString ||
           t == TokenType::KwVoid;
}

} // namespace nz
