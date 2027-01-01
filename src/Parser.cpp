#include "Parser.hpp"
#include "Diagnostics.hpp"
#include "PackageName.hpp"
#include <iostream>
#include <cctype>

namespace nz {

Parser::Parser(Lexer& lexer) : lexer_(lexer) {
    advance(); // load first token
}

void Parser::advance() {
    previous_ = current_;
    if (previous_.type == TokenType::LBrace) ++depth_;
    else if (previous_.type == TokenType::RBrace && depth_ > 0) --depth_;
    else if (previous_.type == TokenType::LParen) ++paren_;
    else if (previous_.type == TokenType::RParen && paren_ > 0) --paren_;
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

bool Parser::isKeywordToken(TokenType t) {
    return t >= TokenType::KwInt && t <= TokenType::KwProtected;
}

// "identifier 'x'", "keyword 'class'", "end of file", "';'" ... (used in "found ..." messages)
std::string Parser::describe(const Token& t) {
    switch (t.type) {
        case TokenType::Eof:           return "end of file";
        case TokenType::StringLiteral:
        case TokenType::RawStringLiteral: return "a string literal";
        case TokenType::IntLiteral:
        case TokenType::DoubleLiteral: return "the number " + t.lexeme;
        case TokenType::Ident:         return "identifier '" + t.lexeme + "'";
        default: break;
    }
    if (isKeywordToken(t.type)) return "keyword '" + t.lexeme + "'";
    return "'" + t.lexeme + "'";
}

// Position just after `t` (where a missing ';' or ')' really belongs).
Token Parser::endOf(const Token& t) const {
    Token e = t;
    e.column = t.column + Diagnostics::tokenSpan(t);
    return e;
}

Token Parser::consume(TokenType type, const std::string& message) {
    if (check(type)) {
        advance();
        return previous_;
    }
    std::string msg = message;
    if (type == TokenType::Ident && isKeywordToken(current_.type))
        msg += ", found " + describe(current_) + " (keywords cannot be used as names)";
    else
        msg += ", found " + describe(current_);

    // "missing ';'" is reported at the end of the previous line, not at the start of the next one
    const bool closer = type == TokenType::Semicolon || type == TokenType::RParen ||
                        type == TokenType::RBracket || type == TokenType::RBrace;
    if (closer && previous_.type != TokenType::Eof && previous_.line < current_.line)
        error(endOf(previous_), msg);
    error(current_, msg);
}

// Like consume() for a closing ')' ']' '}' : names the opening token that is never closed.
// Closes a type-argument list. A '>>' token (List<List<int>>) is split in two: the first '>'
// is consumed here and the second one stays as the current token for the enclosing list.
Token Parser::consumeTypeArgsClose(const std::string& message) {
    if (check(TokenType::Shr)) {
        Token first = current_;
        first.type = TokenType::Gt;
        first.lexeme = ">";
        current_.type = TokenType::Gt;
        current_.lexeme = ">";
        current_.column += 1;
        previous_ = first;
        return first;
    }
    return consume(TokenType::Gt, message);
}

Token Parser::consumeClosing(TokenType type, const Token& open, const std::string& what) {
    if (check(type)) {
        advance();
        return previous_;
    }
    const char* closeStr = type == TokenType::RParen ? ")" : type == TokenType::RBracket ? "]" : "}";
    std::string msg = std::string("Missing '") + closeStr + "' " + what + ": the '" + open.lexeme +
                      "' opened at line " + std::to_string(open.line) + ", column " +
                      std::to_string(open.column) + " is never closed (found " + describe(current_) + ")";
    if (previous_.type != TokenType::Eof && previous_.line < current_.line && !check(TokenType::Eof))
        error(endOf(previous_), msg);
    error(current_, msg);
}

void Parser::error(const Token& token, const std::string& message) {
    std::string msg = "Parse error at " + std::to_string(token.line) + ":" +
                      std::to_string(token.column) + " : " + message;
    if (token.type != TokenType::Eof && token.type != TokenType::Error && !token.lexeme.empty()) {
        msg += " (near '" + token.lexeme + "')";
    }
    throw ParseError(token, msg, message);
}

void Parser::synchronize() {
    advance();
    while (current_.type != TokenType::Eof) {
        if (previous_.type == TokenType::Semicolon) return;
        switch (current_.type) {
            case TokenType::KwClass:
            case TokenType::KwInterface:
            case TokenType::KwStruct:
            case TokenType::KwEnum:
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

// Words from other languages that do not exist in .nz: say what to write instead of
// failing later with an unrelated "Expected ';'" message.
void Parser::checkForeignKeyword(const Token& t) {
    if (t.type != TokenType::Ident) return;
    const std::string& w = t.lexeme;
    // "var" is a local type-inference keyword (var x = expr; → mutable).
    // "new" is optional before a constructor (new Dog("Rex") == Dog("Rex")).
    if (w == "let")      error(t, "'let' does not exist in .nz: use 'var' for inferred locals or an explicit type (e.g. int x = 1;)");
    if (w == "final")    error(t, "'final' does not exist in .nz: use 'const'");
    if (w == "dynamic")  error(t, "'dynamic' does not exist in .nz: every variable has a static type");
    if (w == "mixin")    error(t, "'mixin' does not exist in .nz: use an interface or a base class");
    if (w == "async" || w == "await")
        error(t, "'" + w + "' does not exist in .nz: use threads (Thread(function, argument), start(), wait())");
    if (w == "elif" || w == "elsif" || w == "elseif")
        error(t, "'" + w + "' does not exist in .nz: write 'else if (...)'");
    if (w == "foreach")  error(t, "'foreach' does not exist in .nz: write for (Type item : collection) { ... }");
    if (w == "function" || w == "def" || w == "fn" || w == "func")
        error(t, "'" + w + "' does not exist in .nz: declare a function with its return type (e.g. int add(int a, int b) { ... })");
    if (w == "True" || w == "False")
        error(t, "'" + w + "' is not a boolean value in .nz: write " + (w == "True" ? "true" : "false") + " (lowercase)");
}

// ------------------------------------------------------------
// Error reporting and recovery
// ------------------------------------------------------------
void Parser::reportError(const ParseError& e) {
    const std::string key = std::to_string(e.token.file) + ":" + std::to_string(e.token.line) + ":" +
                            std::to_string(e.token.column) + ":" + e.message;
    if (!reported_.insert(key).second) return;           // same error already printed
    ++errorCount_;
    std::cerr << Diagnostics::format(e.token, "error", e.message) << "\n";
    Diagnostics::errorReported();
    if (errorCount_ >= (Diagnostics::immediate() ? Diagnostics::maxErrors() : 20) &&
        !(Diagnostics::immediate() && Diagnostics::maxErrors() == 0) && !tooManyErrors_) {
        tooManyErrors_ = true;
        std::cerr << "error: too many syntax errors (20): stopping here, fix the first ones and compile again\n";
    }
}

bool Parser::safeAdvance() {
    try {
        advance();
        return true;
    } catch (const ParseError& e) {            // a lexical error met while skipping: report it, go on
        reportError(e);
        return false;
    }
}

// Skip the rest of a broken statement / member that lives inside a block whose depth is `depth`:
// stop after its ';', after its own nested {...}, or before the '}' that closes the block.
void Parser::recoverTo(int depth) {
    size_t guard = 0;
    while (!check(TokenType::Eof)) {
        if (tooManyErrors_) { while (!check(TokenType::Eof)) safeAdvance(); return; }
        if (depth_ <= depth) {
            if (check(TokenType::RBrace) && depth_ == depth) { paren_ = 0; return; }   // end of the enclosing block
            if (depth_ < depth) { paren_ = 0; return; }
            if (previous_.type == TokenType::Semicolon && guard > 0 && paren_ == 0) return;   // statement finished
            if (previous_.type == TokenType::RBrace && guard > 0 && paren_ == 0) {            // nested {...} finished
                if (check(TokenType::Semicolon)) safeAdvance();                                // `= {};`
                return;
            }
        }
        safeAdvance();
        ++guard;
    }
}

// Top level: skip to the end of the broken declaration.
void Parser::recoverTopLevel() {
    size_t guard = 0;
    while (!check(TokenType::Eof)) {
        if (tooManyErrors_) { while (!check(TokenType::Eof)) safeAdvance(); return; }
        if (depth_ == 0 && guard > 0) {
            if ((previous_.type == TokenType::Semicolon || previous_.type == TokenType::RBrace) && paren_ == 0) {
                if (previous_.type == TokenType::RBrace && check(TokenType::Semicolon)) safeAdvance();
                return;
            }
            switch (current_.type) {
                case TokenType::KwClass: case TokenType::KwInterface: case TokenType::KwStruct:
                case TokenType::KwEnum:
                case TokenType::KwImport: case TokenType::KwPackage: case TokenType::KwAbstract:
                    return;
                default: break;
            }
        }
        safeAdvance();
        ++guard;
    }
}

void Parser::expectUppercaseStart(const Token& nameTok, const std::string& what) {
    if (nameTok.lexeme.empty() || !std::isupper(static_cast<unsigned char>(nameTok.lexeme[0]))) {
        error(nameTok, what + " name '" + nameTok.lexeme + "' must start with an uppercase letter (e.g. " +
                       (nameTok.lexeme.empty() ? std::string("Name") :
                        std::string(1, char(std::toupper(static_cast<unsigned char>(nameTok.lexeme[0])))) +
                        nameTok.lexeme.substr(1)) + ")");
    }
}

// ------------------------------------------------------------
// Compilation Unit
// ------------------------------------------------------------
std::unique_ptr<CompilationUnit> Parser::parseCompilationUnit(const std::string& filename) {
    auto unit = std::make_unique<CompilationUnit>();
    unit->filename = filename;

    // The program of a .nz file is the list of its top-level statements (there is no main()).
    // They are collected, in source order, together with a marker for each top-level variable that has
    // an initializer, so that `int n = a.length();` runs where it is written and not before the program.
    std::vector<StmtPtr> program;
    bool hasStatement = false;
    Token firstStatement;

    recover_ = true;
    while (!check(TokenType::Eof)) {
        try {
            if (isTopLevelStatementStart()) {
                if (!hasStatement) { hasStatement = true; firstStatement = current_; }
                program.push_back(parseStatement());
            } else {
                DeclPtr d = parseDeclaration();
                if (d->kind == DeclKind::Global) {
                    VarDeclStmt* v = static_cast<GlobalDecl*>(d.get())->var.get();
                    if (v->initializer) program.push_back(std::make_unique<GlobalInitStmt>(v->location, v));
                }
                unit->declarations.push_back(std::move(d));
            }
        } catch (const ParseError& e) {
            reportError(e);
            recoverTopLevel();
        }
        if (tooManyErrors_) break;
    }
    recover_ = false;
    // Any syntax error (e.g. the forbidden `int[] a = {};`) stops the compilation.
    if (errorCount_ > 0) return nullptr;

    if (hasStatement) {
        // Internal entry function "main" = the top-level statements. The driver accepts it only in main.nz.
        for (auto& st : program)
            if (st->kind == StmtKind::GlobalInit) static_cast<GlobalInitStmt*>(st.get())->var->initInPlace = true;
        auto body = std::make_unique<BlockStmt>(firstStatement, std::move(program));
        unit->declarations.push_back(std::make_unique<FunctionDecl>(
            firstStatement, Type(TypeKind::Void), "main", std::vector<Param>{}, std::move(body)));
    }
    return unit;
}

// ------------------------------------------------------------
// Declarations
// ------------------------------------------------------------
DeclPtr Parser::parseDeclaration() {
    if (check(TokenType::RBrace))
        error(current_, "Unexpected '}': there is no matching '{' (one '}' too many?)");
    if (check(TokenType::KwElse))
        error(current_, "'else' without a matching 'if' (is there a ';' or a missing '{' / '}' before it?)");
    if (check(TokenType::KwCase))
        error(current_, "'case' is only allowed inside a switch statement");
    if (check(TokenType::KwCatch))
        error(current_, "'catch' without a matching 'try' block");
    if (check(TokenType::KwFinally))
        error(current_, "'finally' without a matching 'try' block");
    checkForeignKeyword(current_);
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
    if (match(TokenType::KwEnum)) {
        return parseEnum();
    }

    // Native C ABI declaration: extern int native_function(int value);
    // `extern` remains a contextual identifier so it does not change the existing keyword set.
    bool isExtern = check(TokenType::Ident) && current_.lexeme == "extern";
    if (isExtern) advance();

    // Function or variable at top level? For now treat as function / main
    bool isStatic = match(TokenType::KwStatic);
    if (match(TokenType::KwConst)) {
        StmtPtr v = parseVarDecl(true);
        Token loc = v->location;
        return std::make_unique<GlobalDecl>(loc, std::unique_ptr<VarDeclStmt>(static_cast<VarDeclStmt*>(v.release())));
    }

    // Top-level var name = expr;  (mutable, type inferred) — same shape as a statement.
    if (check(TokenType::Ident) && current_.lexeme == "var") {
        advance();
        Token name = consume(TokenType::Ident, "Expected variable name after 'var'");
        if (!match(TokenType::Assign))
            error(name, "'var' requires an initializer (var name = value;) so the type can be inferred");
        ExprPtr init = parseExpr();
        consume(TokenType::Semicolon, "Expected ';' after variable declaration");
        Type ty; // Unknown → inferred
        auto v = std::make_unique<VarDeclStmt>(name, /*isConst*/ false, std::move(ty), name.lexeme, std::move(init));
        return std::make_unique<GlobalDecl>(name, std::move(v));
    }

    // Look ahead for type + name + '(' → function
    // Simplified: if we see a type keyword or Ident followed later by '(', treat as function
    if (isTypeKeyword(current_.type) || check(TokenType::Ident) || check(TokenType::KwVoid)) {
        Type retType = parseType();
        Token nameTok = consume(TokenType::Ident, "Expected a function or variable name after the type");

        if (check(TokenType::Lt) || check(TokenType::LParen)) {
            // Function (optionally generic: name<T>(...))
            if (nameTok.lexeme == "main")
                error(nameTok, "'main' is no longer a function: write the statements of the program directly in main.nz, "
                               "without void main() (command-line arguments: System.args() from nz.system, "
                               "exit code: exit(code))");
            auto typeParams = parseTypeParamList();
            auto params = parseParameterList();
            StmtPtr body;
            if (isExtern) {
                if (isStatic) error(nameTok, "Native extern functions cannot be static");
                if (!typeParams.empty()) error(nameTok, "Native extern functions cannot be generic");
                for (const auto& param : params)
                    if (param.defaultValue) error(nameTok, "Native extern parameters cannot have default values");
                consume(TokenType::Semicolon, "Expected ';' after native function declaration");
            } else {
                body = check(TokenType::FatArrow) ? parseArrowBody(retType) : parseBlock();
            }

            auto fn = std::make_unique<FunctionDecl>(nameTok, std::move(retType), nameTok.lexeme,
                                                     std::move(params), std::move(body));
            fn->typeParams = std::move(typeParams);
            fn->isStatic = isStatic;
            fn->isExtern = isExtern;
            return fn;
        } else {
            if (isExtern) error(nameTok, "'extern' can only declare a native function");
            // Global variable
            ExprPtr init = nullptr;
            if (match(TokenType::Assign)) init = parseExpr();
            consume(TokenType::Semicolon, "Expected ';' after variable declaration");
            return std::make_unique<GlobalDecl>(nameTok, std::make_unique<VarDeclStmt>(
                nameTok, false, std::move(retType), nameTok.lexeme, std::move(init)));
        }
    }

    error(current_, "Expected declaration (import, class, interface, struct or function), found " + describe(current_));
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
    if (!isValidPackageName(name))
        error(first, "Package names must contain only lowercase letters a-z, separated by dots");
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
    if (!isValidPackageName(name))
        error(first, "Package names must contain only lowercase letters a-z, separated by dots");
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
        cls->typeParams = parseTypeParamList();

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

        Token classOpen = consume(TokenType::LBrace, "Expected '{' before class body");
        const int classDepth = depth_;

        while (!check(TokenType::RBrace) && !check(TokenType::Eof)) {
          try {
            // Access modifiers (optional, default Protected). Only meaningful inside class.
            // Defaults when no modifier is written: fields are protected; methods and constructors
            // are public (so a library or a small program does not need a `public` everywhere).
            bool explicitAccess = true;
            AccessLevel access = AccessLevel::Protected;
            if (match(TokenType::KwPublic)) access = AccessLevel::Public;
            else if (match(TokenType::KwPrivate)) access = AccessLevel::Private;
            else if (match(TokenType::KwProtected)) access = AccessLevel::Protected;
            else explicitAccess = false;

            bool isStatic = match(TokenType::KwStatic);
            bool isOverride = match(TokenType::KwOverride);
            bool isConst = match(TokenType::KwConst);

            // Constructor?  ClassName ( ... )  – constructors default to Public
            if (check(TokenType::Ident) && current_.lexeme == cls->name && lexer_.peekToken().type == TokenType::LParen) {
                Token ctorName = consume(TokenType::Ident, "");
                auto params = parseParameterList();
                auto body = parseBlock();
                auto ctor = std::make_unique<ConstructorDecl>(ctorName, cls->name, std::move(params), std::move(body));
                ctor->access = explicitAccess ? access : AccessLevel::Public;   // constructors default public
                cls->members.push_back(std::move(ctor));
                continue;
            }

            // Method or field
            Type t = parseType();
            Token nameTok = consume(TokenType::Ident, "Expected a member name (field or method) after the type");

            if (check(TokenType::Lt) || check(TokenType::LParen)) {
                // Method (optionally generic)
                auto typeParams = parseTypeParamList();
                std::vector<Param> params;
                if (check(TokenType::LParen)) {
                    params = parseParameterList();
                }
                StmtPtr body = nullptr;
                if (check(TokenType::FatArrow)) {
                    body = parseArrowBody(t);
                } else if (check(TokenType::LBrace)) {
                    body = parseBlock();
                } else {
                    // abstract / interface style – just signature
                    consume(TokenType::Semicolon, "Expected ';' after method signature");
                }

                auto method = std::make_unique<FunctionDecl>(nameTok, std::move(t), nameTok.lexeme,
                                                             std::move(params), std::move(body));
                method->typeParams = std::move(typeParams);
                method->isStatic = isStatic;
                method->isOverride = isOverride;
                method->access = explicitAccess ? access : AccessLevel::Public;   // methods default public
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
          } catch (const ParseError& e) {
              if (!recover_) throw;
              reportError(e);
              recoverTo(classDepth);
              if (tooManyErrors_) break;
          }
        }

        if (check(TokenType::Eof) && tooManyErrors_) return cls;
        consumeClosing(TokenType::RBrace, classOpen, "to end the class body");
        return cls;
    }

    if (match(TokenType::KwInterface)) {
        Token nameTok = consume(TokenType::Ident, "Expected interface name");
        expectUppercaseStart(nameTok, "Interface");
        auto iface = std::make_unique<InterfaceDecl>(nameTok, nameTok.lexeme);
        iface->typeParams = parseTypeParamList();
        if (match(TokenType::KwExtends)) {            // interface B extends A, C { ... }
            do {
                Token parent = consume(TokenType::Ident, "Expected parent interface name");
                iface->parents.push_back(parent.lexeme);
            } while (match(TokenType::Comma));
        }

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
        strct->typeParams = parseTypeParamList();

        consume(TokenType::LBrace, "Expected '{' before struct body");
        while (!check(TokenType::RBrace) && !check(TokenType::Eof)) {
            // A struct is plain data: fields only. Methods and constructors belong in a class.
            if (check(TokenType::Ident) && current_.lexeme == strct->name && lexer_.peekToken().type == TokenType::LParen)
                error(current_, "struct '" + strct->name + "' cannot have a constructor: a struct holds fields only "
                                "(create it with " + strct->name + "() and assign its fields, or use a class)");
            Type t = parseType();
            Token fname = consume(TokenType::Ident, "Expected field name");
            if (check(TokenType::LParen) || check(TokenType::Lt))
                error(fname, "struct '" + strct->name + "' cannot have methods ('" + fname.lexeme + "'): a struct holds "
                             "fields only; declare a class if you need behaviour");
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

DeclPtr Parser::parseEnum() {
    // enum Name { A, B, C }
    Token nameTok = consume(TokenType::Ident, "Expected enum name");
    auto en = std::make_unique<EnumDecl>(nameTok, nameTok.lexeme);
    consume(TokenType::LBrace, "Expected '{' after enum name");
    if (!check(TokenType::RBrace)) {
        do {
            Token v = consume(TokenType::Ident, "Expected enum variant name");
            en->variants.push_back(v.lexeme);
        } while (match(TokenType::Comma));
        // allow trailing comma
        if (check(TokenType::Comma)) advance();
    }
    consume(TokenType::RBrace, "Expected '}' after enum variants");
    return en;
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
// Does the identifier under the cursor start a declaration (`Type name`, `Type[] name`, `Generic<T> name`)
// rather than an expression statement (`name = 1;`, `name.call();`, `name(...)`)?
// The generic case must be recognized before parsing an expression,
// otherwise `List<int> items = ...` is misread as `List < int`.
bool Parser::startsDeclaration() {
    // "var" is a keyword-like binding introducer, never a user type name.
    if (current_.type == TokenType::Ident && current_.lexeme == "var")
        return false;
    Token next = lexer_.peekToken();
    bool genericDeclaration = false;
    if (next.type == TokenType::Lt) {
        size_t k = 0;
        int angleDepth = 0;
        bool closed = false;
        for (; k < 64; ++k) {
            Token t = lexer_.peekAhead(k);
            if (t.type == TokenType::Lt) ++angleDepth;
            else if (t.type == TokenType::Gt || t.type == TokenType::Shr) {
                // '>>' closes two levels (List<List<int>> x)
                angleDepth -= (t.type == TokenType::Shr) ? 2 : 1;
                if (angleDepth <= 0) { ++k; closed = (angleDepth == 0); break; }
            } else if (t.type == TokenType::Eof || t.type == TokenType::Semicolon ||
                       t.type == TokenType::LBrace || t.type == TokenType::RBrace) {
                break;
            }
        }
        genericDeclaration = closed && lexer_.peekAhead(k).type == TokenType::Ident;
    }
    return next.type == TokenType::Ident || genericDeclaration ||
           (next.type == TokenType::LBracket && lexer_.peekSecondToken().type == TokenType::RBracket);
}

// Top level of a file: is the next thing a statement of the program (the body of main.nz)
// rather than a declaration (import, class, interface, struct, function, global variable)?
bool Parser::isTopLevelStatementStart() {
    switch (current_.type) {
        case TokenType::KwIf: case TokenType::KwWhile: case TokenType::KwDo: case TokenType::KwFor:
        case TokenType::KwSwitch: case TokenType::KwReturn: case TokenType::KwBreak:
        case TokenType::KwContinue: case TokenType::KwTry: case TokenType::KwThrow:
        case TokenType::LBrace:
            return true;
        // declarations
        case TokenType::KwImport: case TokenType::KwPackage: case TokenType::KwClass:
        case TokenType::KwInterface: case TokenType::KwStruct: case TokenType::KwEnum:
        case TokenType::KwAbstract:
        case TokenType::KwStatic: case TokenType::KwConst: case TokenType::KwVoid:
            return false;
        // stray tokens: parseDeclaration reports the proper error
        case TokenType::KwElse: case TokenType::KwCase: case TokenType::KwCatch: case TokenType::KwFinally:
        case TokenType::RBrace: case TokenType::RParen: case TokenType::RBracket:
        case TokenType::Semicolon: case TokenType::Eof:
            return false;
        case TokenType::Ident:
            if (current_.lexeme == "extern") return false; // native C ABI declaration
            // "var name = expr" is a statement (local/top-level inferred mutable binding)
            if (current_.lexeme == "var") return true;
            // optional "new Type(...)" is an expression statement
            if (current_.lexeme == "new") return true;
            return !startsDeclaration();
        default:
            return !isTypeKeyword(current_.type);   // int x ...: declaration; anything else: expression statement
    }
}

// Two swapped letters always count; one missing, extra or wrong letter only before a block.
static bool isMisspelling(const std::string& w, const std::string& k, bool beforeBlock) {
    if (w == k) return false;
    size_t i = 0;
    while (i < w.size() && i < k.size() && w[i] == k[i]) ++i;
    if (w.size() == k.size() && i + 1 < w.size() && w[i] == k[i + 1] && w[i + 1] == k[i] &&
        w.compare(i + 2, std::string::npos, k, i + 2, std::string::npos) == 0)
        return true;
    if (!beforeBlock || k.size() < 4) return false;
    const size_t skipW = w.size() >= k.size() ? 1 : 0, skipK = k.size() >= w.size() ? 1 : 0;
    return i <= w.size() && i <= k.size() &&
           w.substr(std::min(i + skipW, w.size())) == k.substr(std::min(i + skipK, k.size()));
}

StmtPtr Parser::parseStatement() {
    NestingGuard guard(*this);
    if (check(TokenType::KwElse))
        error(current_, "'else' without a matching 'if' (is there a ';' or a missing '{' / '}' before it?)");
    if (check(TokenType::KwCase))
        error(current_, "'case' is only allowed inside a switch statement");
    if (check(TokenType::KwCatch))
        error(current_, "'catch' without a matching 'try' block");
    if (check(TokenType::KwFinally))
        error(current_, "'finally' without a matching 'try' block");
    if (check(TokenType::Semicolon))
        error(current_, "Unexpected ';': empty statement (for an empty body write {})");
    if (check(TokenType::RParen) || check(TokenType::RBracket))
        error(current_, "Unexpected '" + current_.lexeme + "': there is no matching '" +
                        (check(TokenType::RParen) ? "(" : "[") + "'");
    if (check(TokenType::Ident)) checkForeignKeyword(current_);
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
    // Local type inference: var name = expr;  (same as const name = expr but mutable)
    if (check(TokenType::Ident) && current_.lexeme == "var") {
        advance();  // consume 'var'
        Token name = consume(TokenType::Ident, "Expected variable name after 'var'");
        if (!match(TokenType::Assign))
            error(name, "'var' requires an initializer (var name = value;) so the type can be inferred");
        ExprPtr init = parseExpr();
        consume(TokenType::Semicolon, "Expected ';' after variable declaration");
        Type t; // Unknown → inferred in semantic analysis
        return std::make_unique<VarDeclStmt>(name, false, std::move(t), name.lexeme, std::move(init));
    }
    if (match(TokenType::KwStatic)) {     // static local variable: kept between calls, starts at 0 / 0.0 / false / ""
        Token st = previous_;
        if (!(isTypeKeyword(current_.type) || (check(TokenType::Ident) && startsDeclaration())))
            error(st, "'static' inside a function must be followed by a variable declaration (static int count;)");
        StmtPtr v = parseVarDecl(false);
        static_cast<VarDeclStmt*>(v.get())->isStatic = true;
        return v;
    }

    // Variable declaration: type name ...  (built-in or user-defined type)
    // Heuristic: type-keyword  OR  Ident followed by another Ident (or Ident[])
    if (isTypeKeyword(current_.type)) {
        return parseVarDecl(false);
    }
    if (check(TokenType::Ident) && startsDeclaration()) return parseVarDecl(false);

    if (check(TokenType::LBrace))    return parseBlock();

    // Expression statement
    const Token first = current_;
    ExprPtr expr;
    try {
        expr = parseExpr();
        consume(TokenType::Semicolon, "Expected ';' after expression");
    } catch (const ParseError& e) {
        // misspelt keyword: "whlie (x) {", "fro (int i = 0; ...)"
        if (first.type == TokenType::Ident) {
            const std::string& w = first.lexeme;
            for (const std::string k : {"if", "while", "for", "switch"}) {
                if (!isMisspelling(w, k, check(TokenType::LBrace))) continue;
                error(first, "Unknown keyword '" + w + "': did you mean '" + k + "'?");
            }
        }
        throw;
    }
    return std::make_unique<ExprStmt>(previous_, std::move(expr));
}

// `=> expression;` is short for `{ return expression; }` (`{ expression; }` when void).
StmtPtr Parser::parseArrowBody(const Type& returnType) {
    Token arrow = consume(TokenType::FatArrow, "Expected '=>'");
    ExprPtr value = parseExpr();
    consume(TokenType::Semicolon, "Expected ';' after '=>' body");
    std::vector<StmtPtr> stmts;
    if (returnType.kind == TypeKind::Void) stmts.push_back(std::make_unique<ExprStmt>(arrow, std::move(value)));
    else stmts.push_back(std::make_unique<ReturnStmt>(arrow, std::move(value)));
    return std::make_unique<BlockStmt>(arrow, std::move(stmts));
}

StmtPtr Parser::parseBlock() {
    Token lbrace = consume(TokenType::LBrace, "Expected '{' to start a block");
    const int myDepth = depth_;
    std::vector<StmtPtr> stmts;
    while (!check(TokenType::RBrace) && !check(TokenType::Eof)) {
        if (!recover_) {
            stmts.push_back(parseStatement());
            continue;
        }
        try {
            stmts.push_back(parseStatement());
        } catch (const ParseError& e) {
            reportError(e);
            recoverTo(myDepth);
            if (tooManyErrors_) break;
        }
    }
    if (check(TokenType::Eof) && recover_ && errorCount_ > 0 && tooManyErrors_)
        return std::make_unique<BlockStmt>(lbrace, std::move(stmts));
    consumeClosing(TokenType::RBrace, lbrace, "to end the block");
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
        // Type name :     Type[] name :     Type[][] name :
        size_t k = 0;
        Token t = lexer_.peekAhead(k);
        while (t.type == TokenType::LBracket && lexer_.peekAhead(k + 1).type == TokenType::RBracket) {
            k += 2;
            t = lexer_.peekAhead(k);
        }
        if (t.type == TokenType::Ident && lexer_.peekAhead(k + 1).type == TokenType::Colon)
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
        //   for (int __nz_fe_i = 0; __nz_fe_i < __nz_fe_arr.length(); __nz_fe_i++) {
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

        // __nz_fe_i < __nz_fe_arr.length()
        auto idxIdent = std::make_unique<IdentExpr>(forTok, idxName);
        auto arrIdentForLen = std::make_unique<IdentExpr>(forTok, arrName);
        auto lenMember = std::make_unique<MemberExpr>(forTok, std::move(arrIdentForLen), "length");
        auto lenCall = std::make_unique<CallExpr>(forTok, std::move(lenMember), std::vector<ExprPtr>{});
        auto cond = std::make_unique<BinaryExpr>(
            forTok, TokenType::Lt, std::move(idxIdent), std::move(lenCall));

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
        if (check(TokenType::Ident) && current_.lexeme == "var") {   // for (var x = 0; ...)
            init = parseStatement();   // consumes ';'
        } else if (check(TokenType::KwConst) || isTypeKeyword(current_.type) ||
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
    Type catchType(TypeKind::String);
    std::string catchName;
    StmtPtr catchBody;
    StmtPtr finallyBody;
    if (match(TokenType::KwCatch)) {
        consume(TokenType::LParen, "Expected '(' after catch");
        // catch (Kind name)  /  catch (string name)  or  catch (name)  → string (any exception) by default
        if (isTypeKeyword(current_.type) ||
            (check(TokenType::Ident) && std::isupper(static_cast<unsigned char>(current_.lexeme[0])))) {
            // might be type then name
            Token next = lexer_.peekToken();
            if (next.type == TokenType::Ident) {
                catchType = parseType();
            }
        }
        Token nameTok = consume(TokenType::Ident, "Expected catch variable name");
        catchName = nameTok.lexeme;
        consume(TokenType::RParen, "Expected ')' after catch parameter");
        catchBody = parseBlock();
    }
    if (match(TokenType::KwFinally)) finallyBody = parseBlock();
    if (!catchBody && !finallyBody)
        error(previous_, "Expected 'catch' or 'finally' after try block");
    return std::make_unique<TryStmt>(tryTok, std::move(body), std::move(catchType),
                                     std::move(catchName), std::move(catchBody), std::move(finallyBody));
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
    NestingGuard guard(*this);
    // Lambda: n => expr   or   (n) => expr
    const bool bare = check(TokenType::Ident) && lexer_.peekToken().type == TokenType::FatArrow;
    const bool paren = check(TokenType::LParen) && lexer_.peekAhead(0).type == TokenType::Ident &&
                       lexer_.peekAhead(1).type == TokenType::RParen &&
                       lexer_.peekAhead(2).type == TokenType::FatArrow;
    if (bare || paren) {
        if (paren) advance();
        Token param = consume(TokenType::Ident, "Expected lambda parameter name");
        if (paren) consume(TokenType::RParen, "Expected ')'");
        consume(TokenType::FatArrow, "Expected '=>'");
        ExprPtr body = parseExpr();
        return std::make_unique<LambdaExpr>(param, param.lexeme, std::move(body));
    }
    auto expr = parseTernary();

    if (match(TokenType::Assign) || match(TokenType::PlusEq) || match(TokenType::MinusEq) ||
        match(TokenType::StarEq) || match(TokenType::SlashEq) || match(TokenType::PercentEq) ||
        match(TokenType::BitOrEq) || match(TokenType::BitAndEq) || match(TokenType::BitXorEq) ||
        match(TokenType::ShlEq) || match(TokenType::ShrEq)) {
        Token op = previous_;
        if (expr->kind != ExprKind::Ident && expr->kind != ExprKind::Member && expr->kind != ExprKind::Index)
            error(op, "Invalid assignment target: the left side of '" + op.lexeme +
                      "' must be a variable, a field or an array element (e.g. x = 1, p.age = 1, a[0] = 1)");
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
    NestingGuard guard(*this);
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
            Token lparen = previous_;
            std::vector<ExprPtr> args;
            if (!check(TokenType::RParen)) {
                do {
                    args.push_back(parseExpr());
                } while (match(TokenType::Comma));
            }
            Token rparen = consumeClosing(TokenType::RParen, lparen, "after the arguments");
            expr = std::make_unique<CallExpr>(rparen, std::move(expr), std::move(args));
        } else if (match(TokenType::Dot)) {
            Token name = consume(TokenType::Ident, "Expected member name after '.'");
            expr = std::make_unique<MemberExpr>(name, std::move(expr), name.lexeme);
        } else if (match(TokenType::LBracket)) {
            Token lbr = previous_;
            auto index = parseExpr();
            Token rb = consumeClosing(TokenType::RBracket, lbr, "after the index");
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
    if (match(TokenType::RawStringLiteral)) {
        // Escape the text so that splitInterpolation() gives it back unchanged.
        std::string value;
        value.reserve(previous_.lexeme.size());
        for (char ch : previous_.lexeme) {
            if (ch == '\r') continue;  // same result with CRLF and LF source files
            if (ch == '\\' || ch == '{' || ch == '}') value.push_back('\\');
            value.push_back(ch);
        }
        return std::make_unique<LiteralExpr>(previous_, LiteralExpr::LitKind::String, value);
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

    // Optional `new` before constructor (new Chien(...) is the same as Chien(...))
    if (check(TokenType::Ident) && current_.lexeme == "new") {
        // Look ahead: new Type(...)
        Token peek = lexer_.peekToken();
        if (peek.type == TokenType::Ident && !peek.lexeme.empty()
            && std::isupper(static_cast<unsigned char>(peek.lexeme[0]))) {
            advance(); // consume 'new'
        }
    }

    // Constructor call: Type(...) or Type<Args>(...)
    if (check(TokenType::Ident) && std::isupper(static_cast<unsigned char>(current_.lexeme[0]))) {
        if (check(TokenType::Ident)) {
            Token typeName = consume(TokenType::Ident, "Expected type name");
            std::vector<Type> targs;
            if (match(TokenType::Lt)) {
                do {
                    targs.push_back(parseType());
                } while (match(TokenType::Comma));
                consumeTypeArgsClose("Expected '>' after type arguments");
            }
            if (check(TokenType::LParen)) {
                std::vector<ExprPtr> args;
                consume(TokenType::LParen, "");
                if (!check(TokenType::RParen)) {
                    do {
                        args.push_back(parseExpr());
                    } while (match(TokenType::Comma));
                }
                consume(TokenType::RParen, "Expected ')' after constructor arguments");
                auto ctor = std::make_unique<ConstructExpr>(typeName, typeName.lexeme, std::move(args));
                ctor->typeArgs = std::move(targs);
                return ctor;
            }
            // Not a call – just an identifier (type args alone are invalid here)
            return std::make_unique<IdentExpr>(typeName, typeName.lexeme);
        }
    }

    if (check(TokenType::Ident)) checkForeignKeyword(current_);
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
        consumeClosing(TokenType::RBracket, lbracket, "to end the array literal");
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
        Token lp = previous_;
        auto expr = parseExpr();
        consumeClosing(TokenType::RParen, lp, "after the expression");
        return expr;
    }

    if (check(TokenType::RBrace) || check(TokenType::Semicolon) || check(TokenType::RParen) ||
        check(TokenType::RBracket) || check(TokenType::Comma) || check(TokenType::Eof)) {
        Token at = (previous_.type != TokenType::Eof && previous_.line < current_.line) ? endOf(previous_) : current_;
        error(at, "Expected expression, found " + describe(current_) + " (a value is missing before it)");
    }
    if (isKeywordToken(current_.type))
        error(current_, "Expected expression, found " + describe(current_) + " (keywords cannot be used as values)");
    error(current_, "Expected expression, found " + describe(current_));
}

// ------------------------------------------------------------
// Type
// ------------------------------------------------------------

std::vector<std::string> Parser::parseTypeParamList() {
    std::vector<std::string> params;
    if (!match(TokenType::Lt)) return params;
    do {
        Token t = consume(TokenType::Ident, "Expected type parameter name");
        params.push_back(t.lexeme);
    } while (match(TokenType::Comma));
    consume(TokenType::Gt, "Expected '>' after type parameters");
    return params;
}

Type Parser::parseType() {
    NestingGuard guard(*this);
    Type t;
    if (match(TokenType::KwInt))         t.kind = TypeKind::Int;
    else if (match(TokenType::KwBool))   t.kind = TypeKind::Bool;
    else if (match(TokenType::KwDouble)) t.kind = TypeKind::Double;
    else if (match(TokenType::KwString)) t.kind = TypeKind::String;
    else if (match(TokenType::KwVoid))   t.kind = TypeKind::Void;
    else if (check(TokenType::Ident)) {
        checkForeignKeyword(current_);
        advance();
        t.kind = TypeKind::Class;   // or Struct / Interface / TypeParam – resolved later
        t.name = previous_.lexeme;

        // Generic type arguments: List<int>, Map<string, int>
        if (match(TokenType::Lt)) {
            do {
                t.typeArgs.push_back(parseType());
            } while (match(TokenType::Comma));
            consumeTypeArgsClose("Expected '>' after type arguments");
            t.kind = TypeKind::Generic;
        }
    } else {
        error(current_, "Expected a type (int, double, bool, string, void or a class name), found " + describe(current_));
    }

    // Array: Type[]  Type[][]  Type[][][] ... (an array of arrays)
    while (check(TokenType::LBracket)) {
        advance();
        if (!check(TokenType::RBracket))
            error(current_, "Expected ']' to complete the array type: array sizes are not part of the type "
                            "(write int[] a; a = [1, 2, 3]; or int[][] grid; grid = [[1, 2], [3, 4]];)");
        consume(TokenType::RBracket, "Expected ']' after array type");
        Type arr;
        arr.kind = TypeKind::Array;
        arr.element = std::make_shared<Type>(std::move(t));
        t = std::move(arr);
    }
    return t;
}

bool Parser::isTypeKeyword(TokenType t) const {
    return t == TokenType::KwInt || t == TokenType::KwBool ||
           t == TokenType::KwDouble || t == TokenType::KwString ||
           t == TokenType::KwVoid;
}

} // namespace nz
