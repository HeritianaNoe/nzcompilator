#include "NZAstBuilder.hpp"
#include <cstdlib>
#include <utility>

namespace nz {

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
Token NZAstBuilder::tokenOf(antlr4::Token* t) {
    Token out;
    if (!t) return out;
    out.lexeme = t->getText();
    out.line   = static_cast<int>(t->getLine());
    out.column = static_cast<int>(t->getCharPositionInLine()) + 1;
    return out;
}

TokenType NZAstBuilder::operatorOf(const std::string& s) {
    if (s == "+")  return TokenType::Plus;
    if (s == "-")  return TokenType::Minus;
    if (s == "*")  return TokenType::Star;
    if (s == "/")  return TokenType::Slash;
    if (s == "%")  return TokenType::Percent;
    if (s == "||") return TokenType::OrOr;
    if (s == "&&") return TokenType::AndAnd;
    if (s == "|")  return TokenType::BitOr;
    if (s == "^")  return TokenType::BitXor;
    if (s == "&")  return TokenType::BitAnd;
    if (s == "==") return TokenType::EqEq;
    if (s == "!=") return TokenType::NotEq;
    if (s == "<")  return TokenType::Lt;
    if (s == "<=") return TokenType::Le;
    if (s == ">")  return TokenType::Gt;
    if (s == ">=") return TokenType::Ge;
    if (s == "<<") return TokenType::Shl;
    if (s == ">>") return TokenType::Shr;
    if (s == "!")  return TokenType::Not;
    if (s == "~")  return TokenType::BitNot;
    if (s == "++") return TokenType::PlusPlus;
    if (s == "--") return TokenType::MinusMinus;
    if (s == "=")  return TokenType::Assign;
    if (s == "+=") return TokenType::PlusEq;
    if (s == "-=") return TokenType::MinusEq;
    if (s == "*=") return TokenType::StarEq;
    if (s == "/=") return TokenType::SlashEq;
    if (s == "%=") return TokenType::PercentEq;
    if (s == "|=") return TokenType::BitOrEq;
    if (s == "&=") return TokenType::BitAndEq;
    if (s == "^=") return TokenType::BitXorEq;
    if (s == "<<=") return TokenType::ShlEq;
    if (s == ">>=") return TokenType::ShrEq;
    throw std::runtime_error("Unsupported NZ operator in ANTLR AST builder: " + s);
}

AccessLevel NZAstBuilder::accessOf(NZParser::AccessModifierContext* ctx) {
    if (!ctx) return AccessLevel::Public;
    if (ctx->KW_PRIVATE())   return AccessLevel::Private;
    if (ctx->KW_PROTECTED()) return AccessLevel::Protected;
    return AccessLevel::Public;
}

std::string NZAstBuilder::qualifiedNameText(NZParser::QualifiedNameContext* ctx) {
    if (!ctx) return {};
    std::string s;
    for (auto* id : ctx->IDENTIFIER()) {
        if (!s.empty()) s += '.';
        s += id->getText();
    }
    return s;
}

ExprPtr NZAstBuilder::takeExpr(antlr4::tree::ParseTree* node) {
    if (!node) return {};
    auto value = visit(node);
    if (!value.is<Expr*>())
        throw std::runtime_error("ANTLR visitor did not produce an NZ expression");
    return ExprPtr(value.as<Expr*>());
}

StmtPtr NZAstBuilder::takeStmt(antlr4::tree::ParseTree* node) {
    if (!node) return {};
    auto value = visit(node);
    if (!value.is<Stmt*>())
        throw std::runtime_error("ANTLR visitor did not produce an NZ statement");
    return StmtPtr(value.as<Stmt*>());
}

ExprPtr NZAstBuilder::foldBinary(antlr4::ParserRuleContext* c) {
    if (!c || c->children.empty()) return {};
    ExprPtr lhs = takeExpr(c->children.front());
    for (size_t i = 1; i + 1 < c->children.size(); i += 2) {
        auto* terminal = dynamic_cast<antlr4::tree::TerminalNode*>(c->children[i]);
        if (!terminal) throw std::runtime_error("Malformed binary expression parse tree");
        Token op = tokenOf(terminal->getSymbol());
        ExprPtr rhs = takeExpr(c->children[i + 1]);
        lhs = std::make_unique<BinaryExpr>(op, operatorOf(op.lexeme), std::move(lhs), std::move(rhs));
    }
    return lhs;
}

// ---------------------------------------------------------------------------
// Types — primitives, qualified names, generics, arrays, nullable
// ---------------------------------------------------------------------------
Type NZAstBuilder::buildType(NZParser::TypeContext* ctx) {
    Type t;
    if (!ctx) { t.kind = TypeKind::Unknown; return t; }

    if (ctx->primitiveType()) {
        auto* p = ctx->primitiveType();
        if (p->KW_INT())         t.kind = TypeKind::Int;
        else if (p->KW_BOOL())   t.kind = TypeKind::Bool;
        else if (p->KW_DOUBLE()) t.kind = TypeKind::Double;
        else if (p->KW_STRING()) t.kind = TypeKind::String;
        else if (p->KW_VOID())   t.kind = TypeKind::Void;
        else                     t.kind = TypeKind::Unknown;
    } else if (ctx->qualifiedName()) {
        t.name = qualifiedNameText(ctx->qualifiedName());
        t.kind = TypeKind::Class; // refined later by semantic analysis
        if (ctx->typeArguments()) {
            t.kind = TypeKind::Generic;
            t.typeArgs = buildTypeArgs(ctx->typeArguments());
        }
    }

    // Arrays: each [] wraps element type
    size_t arrayDims = ctx->LBRACK().size();
    for (size_t i = 0; i < arrayDims; ++i) {
        Type arr;
        arr.kind = TypeKind::Array;
        arr.element = std::make_shared<Type>(std::move(t));
        t = std::move(arr);
    }

    // Nullable: T?
    if (ctx->QUESTION()) {
        // Represent nullable by keeping the base type; semantic layer treats '?' via name suffix
        // or a dedicated flag. For AST parity we append '?' to the display name when useful.
        if (!t.name.empty()) t.name += "?";
        else {
            // Encode nullable primitives as name so downstream code can detect them
            switch (t.kind) {
                case TypeKind::Int:    t.name = "int?";    break;
                case TypeKind::Bool:   t.name = "bool?";   break;
                case TypeKind::Double: t.name = "double?"; break;
                case TypeKind::String: t.name = "string?"; break;
                default: break;
            }
        }
    }
    return t;
}

std::vector<std::string> NZAstBuilder::buildTypeParams(NZParser::TypeParametersContext* ctx) {
    std::vector<std::string> out;
    if (!ctx) return out;
    for (auto* id : ctx->IDENTIFIER()) out.push_back(id->getText());
    return out;
}

std::vector<Type> NZAstBuilder::buildTypeArgs(NZParser::TypeArgumentsContext* ctx) {
    std::vector<Type> out;
    if (!ctx) return out;
    for (auto* t : ctx->type()) out.push_back(buildType(t));
    return out;
}

std::vector<Param> NZAstBuilder::buildParams(NZParser::ParameterListContext* ctx) {
    std::vector<Param> out;
    if (!ctx) return out;
    for (auto* p : ctx->parameter()) {
        Param param;
        param.type = buildType(p->type());
        param.name = p->IDENTIFIER()->getText();
        if (p->expression())
            param.defaultValue = std::shared_ptr<Expr>(takeExpr(p->expression()).release());
        out.push_back(std::move(param));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Expressions
// ---------------------------------------------------------------------------
ExprPtr NZAstBuilder::buildExpression(NZParser::ExpressionContext* c) {
    return takeExpr(c);
}

antlrcpp::Any NZAstBuilder::visitExpression(NZParser::ExpressionContext* c) {
    return visit(c->assignmentExpr());
}

antlrcpp::Any NZAstBuilder::visitLogicalOrExpr(NZParser::LogicalOrExprContext* c) {
    return foldBinary(c).release();
}
antlrcpp::Any NZAstBuilder::visitLogicalAndExpr(NZParser::LogicalAndExprContext* c) {
    return foldBinary(c).release();
}
antlrcpp::Any NZAstBuilder::visitBitOrExpr(NZParser::BitOrExprContext* c) {
    return foldBinary(c).release();
}
antlrcpp::Any NZAstBuilder::visitBitXorExpr(NZParser::BitXorExprContext* c) {
    return foldBinary(c).release();
}
antlrcpp::Any NZAstBuilder::visitBitAndExpr(NZParser::BitAndExprContext* c) {
    return foldBinary(c).release();
}
antlrcpp::Any NZAstBuilder::visitEqualityExpr(NZParser::EqualityExprContext* c) {
    return foldBinary(c).release();
}
antlrcpp::Any NZAstBuilder::visitRelationalExpr(NZParser::RelationalExprContext* c) {
    return foldBinary(c).release();
}
antlrcpp::Any NZAstBuilder::visitShiftExpr(NZParser::ShiftExprContext* c) {
    return foldBinary(c).release();
}
antlrcpp::Any NZAstBuilder::visitAdditiveExpr(NZParser::AdditiveExprContext* c) {
    return foldBinary(c).release();
}
antlrcpp::Any NZAstBuilder::visitMultiplicativeExpr(NZParser::MultiplicativeExprContext* c) {
    return foldBinary(c).release();
}

antlrcpp::Any NZAstBuilder::visitAssignmentExpr(NZParser::AssignmentExprContext* c) {
    ExprPtr lhs = takeExpr(c->conditionalExpr());
    if (!c->assignmentExpr()) return lhs.release();
    Token op = tokenOf(c->assignmentOp()->getStart());
    ExprPtr rhs = takeExpr(c->assignmentExpr());
    if (lhs->kind != ExprKind::Ident && lhs->kind != ExprKind::Member && lhs->kind != ExprKind::Index)
        throw std::runtime_error("Invalid assignment target (expected identifier, member or index)");
    // Compound operators are preserved on the token; semantic/codegen desugar as needed.
    return static_cast<Expr*>(new AssignExpr(op, std::move(lhs), std::move(rhs)));
}

antlrcpp::Any NZAstBuilder::visitConditionalExpr(NZParser::ConditionalExprContext* c) {
    ExprPtr cond = takeExpr(c->logicalOrExpr());
    if (c->expression().empty()) return cond.release();
    ExprPtr yes = takeExpr(c->expression(0));
    ExprPtr no  = takeExpr(c->expression(1));
    return static_cast<Expr*>(new TernaryExpr(tokenOf(c->QUESTION()->getSymbol()),
                                              std::move(cond), std::move(yes), std::move(no)));
}

antlrcpp::Any NZAstBuilder::visitUnaryExpr(NZParser::UnaryExprContext* c) {
    if (c->postfixExpr()) return visit(c->postfixExpr());
    auto* term = dynamic_cast<antlr4::tree::TerminalNode*>(c->children.front());
    Token op = tokenOf(term ? term->getSymbol() : nullptr);
    ExprPtr operand = takeExpr(c->unaryExpr());
    return static_cast<Expr*>(new UnaryExpr(op, operatorOf(op.lexeme), std::move(operand)));
}

antlrcpp::Any NZAstBuilder::visitPostfixExpr(NZParser::PostfixExprContext* c) {
    ExprPtr expr = takeExpr(c->primaryExpr());
    for (auto* p : c->postfixPart()) {
        if (p->LPAREN()) {
            std::vector<ExprPtr> args;
            if (p->argumentList())
                for (auto* a : p->argumentList()->expression())
                    args.push_back(takeExpr(a));
            expr = std::make_unique<CallExpr>(tokenOf(p->RPAREN()->getSymbol()),
                                              std::move(expr), std::move(args));
        } else if (p->DOT()) {
            Token name = tokenOf(p->IDENTIFIER()->getSymbol());
            expr = std::make_unique<MemberExpr>(name, std::move(expr), name.lexeme);
        } else if (p->LBRACK()) {
            ExprPtr idx = takeExpr(p->expression());
            expr = std::make_unique<IndexExpr>(tokenOf(p->RBRACK()->getSymbol()),
                                               std::move(expr), std::move(idx));
        } else {
            Token op = tokenOf(p->getStart());
            auto post = std::make_unique<UnaryExpr>(op, operatorOf(op.lexeme), std::move(expr));
            post->postfix = true;
            expr = std::move(post);
        }
    }
    return expr.release();
}

antlrcpp::Any NZAstBuilder::visitPrimaryExpr(NZParser::PrimaryExprContext* c) {
    if (c->literal())      return visit(c->literal());
    if (c->arrayLiteral()) return visit(c->arrayLiteral());
    if (c->mapLiteral())   return visit(c->mapLiteral());
    if (c->KW_THIS())
        return static_cast<Expr*>(new ThisExpr(tokenOf(c->KW_THIS()->getSymbol())));
    if (c->expression())
        return visit(c->expression()); // parenthesised
    if (c->IDENTIFIER()) {
        Token name = tokenOf(c->IDENTIFIER()->getSymbol());
        if (c->LPAREN()) {
            // Constructor call: Name<T>() or Name()
            std::vector<ExprPtr> args;
            if (c->argumentList())
                for (auto* a : c->argumentList()->expression())
                    args.push_back(takeExpr(a));
            auto node = std::make_unique<ConstructExpr>(name, name.lexeme, std::move(args));
            if (c->typeArguments())
                node->typeArgs = buildTypeArgs(c->typeArguments());
            return static_cast<Expr*>(node.release());
        }
        return static_cast<Expr*>(new IdentExpr(name, name.lexeme));
    }
    throw std::runtime_error("Unsupported primary expression in ANTLR AST builder");
}

antlrcpp::Any NZAstBuilder::visitLiteral(NZParser::LiteralContext* c) {
    Token t = tokenOf(c->getStart());
    LiteralExpr::LitKind k;
    if (c->INT_LITERAL() || c->HEX_LITERAL() || c->BINARY_LITERAL() || c->OCTAL_LITERAL())
        k = LiteralExpr::LitKind::Int;
    else if (c->DOUBLE_LITERAL())
        k = LiteralExpr::LitKind::Double;
    else if (c->STRING_LITERAL() || c->CHAR_LITERAL())
        k = LiteralExpr::LitKind::String;
    else if (c->KW_TRUE() || c->KW_FALSE())
        k = LiteralExpr::LitKind::Bool;
    else
        k = LiteralExpr::LitKind::Null;
    return static_cast<Expr*>(new LiteralExpr(t, k, t.lexeme, false));
}

antlrcpp::Any NZAstBuilder::visitArrayLiteral(NZParser::ArrayLiteralContext* c) {
    std::vector<ExprPtr> elems;
    for (auto* e : c->expression()) elems.push_back(takeExpr(e));
    return static_cast<Expr*>(new ArrayLiteralExpr(tokenOf(c->LBRACK()->getSymbol()), std::move(elems)));
}

antlrcpp::Any NZAstBuilder::visitMapLiteral(NZParser::MapLiteralContext* c) {
    std::vector<std::pair<ExprPtr, ExprPtr>> entries;
    for (auto* e : c->mapEntry()) {
        entries.emplace_back(takeExpr(e->expression(0)), takeExpr(e->expression(1)));
    }
    return static_cast<Expr*>(new MapLiteralExpr(tokenOf(c->LBRACE()->getSymbol()), std::move(entries)));
}

// ---------------------------------------------------------------------------
// Statements
// ---------------------------------------------------------------------------
antlrcpp::Any NZAstBuilder::visitBlock(NZParser::BlockContext* c) {
    auto block = std::make_unique<BlockStmt>(tokenOf(c->LBRACE()->getSymbol()));
    for (auto* s : c->statement())
        block->statements.push_back(takeStmt(s));
    return static_cast<Stmt*>(block.release());
}

antlrcpp::Any NZAstBuilder::visitBlockStatement(NZParser::BlockStatementContext* c) {
    return visit(c->block());
}

StmtPtr NZAstBuilder::buildVariableDeclAsStmt(NZParser::VariableDeclContext* ctx) {
    bool isConst = ctx->KW_CONST() != nullptr;
    Type ty = buildType(ctx->type());
    Token nameTok = tokenOf(ctx->IDENTIFIER()->getSymbol());
    ExprPtr init;
    if (ctx->expression()) init = takeExpr(ctx->expression());
    return std::make_unique<VarDeclStmt>(nameTok, isConst, std::move(ty), nameTok.lexeme, std::move(init));
}

antlrcpp::Any NZAstBuilder::visitVariableStatement(NZParser::VariableStatementContext* c) {
    return buildVariableDeclAsStmt(c->variableDecl()).release();
}

antlrcpp::Any NZAstBuilder::visitIfStatement(NZParser::IfStatementContext* c) {
    auto* ifs = c->ifStmt();
    Token loc = tokenOf(ifs->KW_IF()->getSymbol());
    ExprPtr cond = takeExpr(ifs->expression());
    StmtPtr thenB = takeStmt(ifs->statement(0));
    StmtPtr elseB;
    if (ifs->statement().size() > 1)
        elseB = takeStmt(ifs->statement(1));
    return static_cast<Stmt*>(new IfStmt(loc, std::move(cond), std::move(thenB), std::move(elseB)));
}

antlrcpp::Any NZAstBuilder::visitWhileStatement(NZParser::WhileStatementContext* c) {
    auto* w = c->whileStmt();
    Token loc = tokenOf(w->KW_WHILE()->getSymbol());
    return static_cast<Stmt*>(new WhileStmt(loc, takeExpr(w->expression()), takeStmt(w->statement())));
}

antlrcpp::Any NZAstBuilder::visitDoWhileStatement(NZParser::DoWhileStatementContext* c) {
    auto* d = c->doWhileStmt();
    Token loc = tokenOf(d->KW_DO()->getSymbol());
    return static_cast<Stmt*>(new DoWhileStmt(loc, takeStmt(d->statement()), takeExpr(d->expression())));
}

antlrcpp::Any NZAstBuilder::visitForStatement(NZParser::ForStatementContext* c) {
    auto* f = c->forStmt();
    Token loc = tokenOf(f->KW_FOR()->getSymbol());
    // foreach: for (Type id : expr)
    if (f->COLON()) {
        Type ty = buildType(f->type());
        Token nameTok = tokenOf(f->IDENTIFIER()->getSymbol());
        ExprPtr coll = takeExpr(f->expression(0));
        // Desugar to a ForStmt whose init is a VarDecl of the iterator type;
        // semantic analysis recognises the foreach pattern via the presence of
        // a single expression and the COLON-derived init.
        auto init = std::make_unique<VarDeclStmt>(nameTok, false, std::move(ty),
                                                  nameTok.lexeme, std::move(coll));
        return static_cast<Stmt*>(new ForStmt(loc, std::move(init), nullptr, nullptr,
                                              takeStmt(f->statement())));
    }
    // C-style for
    StmtPtr init;
    if (f->forInit()) {
        auto* fi = f->forInit();
        if (fi->type()) {
            bool isConst = fi->KW_CONST() != nullptr;
            Type ty = buildType(fi->type());
            Token nameTok = tokenOf(fi->IDENTIFIER()->getSymbol());
            ExprPtr val;
            if (fi->expression()) val = takeExpr(fi->expression());
            init = std::make_unique<VarDeclStmt>(nameTok, isConst, std::move(ty),
                                                 nameTok.lexeme, std::move(val));
        } else if (fi->expression()) {
            init = std::make_unique<ExprStmt>(tokenOf(fi->getStart()), takeExpr(fi->expression()));
        }
    }
    ExprPtr cond, inc;
    // expression() list: optional condition then optional increment
    auto exprs = f->expression();
    size_t idx = 0;
    // After forInit? SEMICOLON expression? SEMICOLON expression?
    // The grammar exposes all expression() children in order.
    if (!exprs.empty()) {
        // Heuristic: first expression after inits is condition if present
        cond = takeExpr(exprs[0]);
        if (exprs.size() > 1) inc = takeExpr(exprs[1]);
    }
    return static_cast<Stmt*>(new ForStmt(loc, std::move(init), std::move(cond),
                                          std::move(inc), takeStmt(f->statement())));
}

antlrcpp::Any NZAstBuilder::visitSwitchStatement(NZParser::SwitchStatementContext* c) {
    auto* s = c->switchStmt();
    Token loc = tokenOf(s->KW_SWITCH()->getSymbol());
    ExprPtr cond = takeExpr(s->expression());
    std::vector<SwitchCase> cases;
    for (auto* arm : s->switchArm()) {
        SwitchCase sc;
        if (arm->KW_CASE())
            sc.value = takeExpr(arm->expression());
        // else default → value stays null
        for (auto* st : arm->statement())
            sc.body.push_back(takeStmt(st));
        cases.push_back(std::move(sc));
    }
    return static_cast<Stmt*>(new SwitchStmt(loc, std::move(cond), std::move(cases)));
}

antlrcpp::Any NZAstBuilder::visitReturnStatement(NZParser::ReturnStatementContext* c) {
    auto* r = c->returnStmt();
    Token loc = tokenOf(r->KW_RETURN()->getSymbol());
    ExprPtr val;
    if (r->expression()) val = takeExpr(r->expression());
    return static_cast<Stmt*>(new ReturnStmt(loc, std::move(val)));
}

antlrcpp::Any NZAstBuilder::visitTryStatement(NZParser::TryStatementContext* c) {
    auto* t = c->tryStmt();
    Token loc = tokenOf(t->KW_TRY()->getSymbol());
    StmtPtr body = takeStmt(t->block(0));
    Type catchTy;
    if (t->type()) catchTy = buildType(t->type());
    else { catchTy.kind = TypeKind::String; catchTy.name = "string"; }
    std::string catchName = t->IDENTIFIER()->getText();
    StmtPtr catchBody = takeStmt(t->block(1));
    // finally is accepted by the grammar; AST currently has no dedicated field —
    // fold into catch body as a sequential block when present (future extension).
    if (t->block().size() > 2) {
        auto finallyBlock = takeStmt(t->block(2));
        auto combined = std::make_unique<BlockStmt>(loc);
        combined->statements.push_back(std::move(catchBody));
        combined->statements.push_back(std::move(finallyBlock));
        catchBody = std::move(combined);
    }
    return static_cast<Stmt*>(new TryStmt(loc, std::move(body), std::move(catchTy),
                                          std::move(catchName), std::move(catchBody)));
}

antlrcpp::Any NZAstBuilder::visitThrowStatement(NZParser::ThrowStatementContext* c) {
    auto* t = c->throwStmt();
    return static_cast<Stmt*>(new ThrowStmt(tokenOf(t->KW_THROW()->getSymbol()),
                                            takeExpr(t->expression())));
}

antlrcpp::Any NZAstBuilder::visitBreakStatement(NZParser::BreakStatementContext* c) {
    return static_cast<Stmt*>(new BreakStmt(tokenOf(c->getStart())));
}

antlrcpp::Any NZAstBuilder::visitContinueStatement(NZParser::ContinueStatementContext* c) {
    return static_cast<Stmt*>(new ContinueStmt(tokenOf(c->getStart())));
}

antlrcpp::Any NZAstBuilder::visitExpressionStatement(NZParser::ExpressionStatementContext* c) {
    // expression SEMICOLON
    auto* child = c->expression();
    return static_cast<Stmt*>(new ExprStmt(tokenOf(c->getStart()), takeExpr(child)));
}

antlrcpp::Any NZAstBuilder::visitEmptyStatement(NZParser::EmptyStatementContext* c) {
    return static_cast<Stmt*>(new EmptyStmt(tokenOf(c->getStart())));
}

// ---------------------------------------------------------------------------
// Declarations
// ---------------------------------------------------------------------------
DeclPtr NZAstBuilder::buildFunctionDecl(NZParser::FunctionDeclContext* ctx,
                                        AccessLevel access, bool isStatic, bool isOverride) {
    Type ret = buildType(ctx->type());
    Token nameTok = tokenOf(ctx->IDENTIFIER()->getSymbol());
    auto params = buildParams(ctx->parameterList());
    StmtPtr body = takeStmt(ctx->block());
    auto fn = std::make_unique<FunctionDecl>(nameTok, std::move(ret), nameTok.lexeme,
                                             std::move(params), std::move(body));
    fn->typeParams = buildTypeParams(ctx->typeParameters());
    fn->isStatic   = isStatic;
    fn->isOverride = isOverride;
    fn->access     = access;
    return fn;
}

DeclPtr NZAstBuilder::buildClassMember(NZParser::ClassMemberContext* ctx,
                                       const std::string& className) {
    AccessLevel access = accessOf(ctx->accessModifier());
    bool isStatic   = ctx->KW_STATIC()   != nullptr;
    bool isOverride = ctx->KW_OVERRIDE() != nullptr;
    bool isConst    = ctx->KW_CONST()    != nullptr;

    // functionDecl form
    if (ctx->functionDecl())
        return buildFunctionDecl(ctx->functionDecl(), access, isStatic, isOverride);

    // field: type IDENTIFIER (= expr)? ;
    if (ctx->type() && ctx->IDENTIFIER() && !ctx->LPAREN()) {
        Type ty = buildType(ctx->type());
        Token nameTok = tokenOf(ctx->IDENTIFIER()->getSymbol());
        ExprPtr init;
        if (ctx->expression()) init = takeExpr(ctx->expression());
        auto field = std::make_unique<FieldDecl>(nameTok, std::move(ty), nameTok.lexeme, std::move(init));
        field->isStatic = isStatic;
        field->isConst  = isConst;
        field->access   = access;
        return field;
    }

    // constructor: IDENTIFIER ( params ) block
    if (!ctx->type() && ctx->IDENTIFIER() && ctx->LPAREN() && ctx->block()) {
        Token nameTok = tokenOf(ctx->IDENTIFIER()->getSymbol());
        auto params = buildParams(ctx->parameterList());
        StmtPtr body = takeStmt(ctx->block());
        auto ctor = std::make_unique<ConstructorDecl>(nameTok, className,
                                                      std::move(params), std::move(body));
        ctor->access = access;
        return ctor;
    }

    // method / abstract: type IDENTIFIER ( params ) (block | ;)
    if (ctx->type() && ctx->IDENTIFIER() && ctx->LPAREN()) {
        Type ret = buildType(ctx->type());
        Token nameTok = tokenOf(ctx->IDENTIFIER()->getSymbol());
        auto params = buildParams(ctx->parameterList());
        StmtPtr body;
        if (ctx->block()) body = takeStmt(ctx->block());
        auto fn = std::make_unique<FunctionDecl>(nameTok, std::move(ret), nameTok.lexeme,
                                                 std::move(params), std::move(body));
        fn->isStatic   = isStatic;
        fn->isOverride = isOverride;
        fn->access     = access;
        return fn;
    }

    throw std::runtime_error("Unsupported class member in ANTLR AST builder");
}

DeclPtr NZAstBuilder::buildDeclaration(NZParser::DeclarationContext* ctx) {
    if (ctx->functionDecl())
        return buildFunctionDecl(ctx->functionDecl());

    if (ctx->classDecl()) {
        auto* c = ctx->classDecl();
        Token nameTok = tokenOf(c->IDENTIFIER()->getSymbol());
        auto cls = std::make_unique<ClassDecl>(nameTok, nameTok.lexeme);
        cls->isAbstract  = c->KW_ABSTRACT() != nullptr;
        cls->typeParams  = buildTypeParams(c->typeParameters());
        if (c->KW_EXTENDS() && c->type())
            cls->baseClass = buildType(c->type()).name;
        if (c->typeList())
            for (auto* t : c->typeList()->type())
                cls->interfaces.push_back(buildType(t).name);
        for (auto* m : c->classMember())
            cls->members.push_back(buildClassMember(m, cls->name));
        return cls;
    }

    if (ctx->interfaceDecl()) {
        auto* i = ctx->interfaceDecl();
        Token nameTok = tokenOf(i->IDENTIFIER()->getSymbol());
        auto iface = std::make_unique<InterfaceDecl>(nameTok, nameTok.lexeme);
        iface->typeParams = buildTypeParams(i->typeParameters());
        if (i->typeList())
            for (auto* t : i->typeList()->type())
                iface->parents.push_back(buildType(t).name);
        for (auto* m : i->classMember())
            iface->members.push_back(buildClassMember(m, iface->name));
        return iface;
    }

    if (ctx->structDecl()) {
        auto* s = ctx->structDecl();
        Token nameTok = tokenOf(s->IDENTIFIER()->getSymbol());
        auto st = std::make_unique<StructDecl>(nameTok, nameTok.lexeme);
        st->typeParams = buildTypeParams(s->typeParameters());
        for (auto* m : s->classMember())
            st->members.push_back(buildClassMember(m, st->name));
        return st;
    }

    if (ctx->enumDecl()) {
        auto* e = ctx->enumDecl();
        Token nameTok = tokenOf(e->IDENTIFIER()->getSymbol());
        auto en = std::make_unique<EnumDecl>(nameTok, nameTok.lexeme);
        // First IDENTIFIER is the enum name; remaining are variants
        auto ids = e->IDENTIFIER();
        for (size_t i = 1; i < ids.size(); ++i)
            en->variants.push_back(ids[i]->getText());
        return en;
    }

    if (ctx->variableDecl()) {
        auto varStmt = buildVariableDeclAsStmt(ctx->variableDecl());
        auto* raw = static_cast<VarDeclStmt*>(varStmt.release());
        return std::make_unique<GlobalDecl>(raw->location, std::unique_ptr<VarDeclStmt>(raw));
    }

    throw std::runtime_error("Unsupported declaration in ANTLR AST builder");
}

// ---------------------------------------------------------------------------
// Compilation unit
// ---------------------------------------------------------------------------
std::unique_ptr<CompilationUnit> NZAstBuilder::build(NZParser::CompilationUnitContext* ctx,
                                                     const std::string& filename) {
    auto unit = std::make_unique<CompilationUnit>();
    unit->filename = filename;

    for (auto* item : ctx->topLevelItem()) {
        if (item->packageDecl()) {
            auto* p = item->packageDecl();
            Token loc = tokenOf(p->KW_PACKAGE()->getSymbol());
            unit->declarations.push_back(
                std::make_unique<PackageDecl>(loc, qualifiedNameText(p->qualifiedName())));
            continue;
        }
        if (item->importDecl()) {
            auto* i = item->importDecl();
            Token loc = tokenOf(i->KW_IMPORT()->getSymbol());
            std::string name;
            if (i->qualifiedName()) name = qualifiedNameText(i->qualifiedName());
            else if (i->STRING_LITERAL()) {
                name = i->STRING_LITERAL()->getText();
                if (name.size() >= 2) name = name.substr(1, name.size() - 2);
            }
            bool packageStyle = i->qualifiedName() != nullptr;
            unit->declarations.push_back(std::make_unique<ImportDecl>(loc, name, packageStyle));
            if (name == "nz.system" || name.rfind("nz.system", 0) == 0)
                unit->systemImported = true;
            continue;
        }
        if (item->declaration()) {
            unit->declarations.push_back(buildDeclaration(item->declaration()));
            continue;
        }
        if (item->statement()) {
            // Top-level statements become GlobalInit markers when they are var decls,
            // otherwise they are stored as a synthetic function body later by the driver.
            // For now attach expression / other statements as a GlobalDecl of a void
            // dummy only when they are variable declarations; other stmts are collected
            // into a synthetic "__toplevel__" block held as a FunctionDecl.
            StmtPtr st = takeStmt(item->statement());
            if (st->kind == StmtKind::VarDecl) {
                auto* raw = static_cast<VarDeclStmt*>(st.release());
                unit->declarations.push_back(
                    std::make_unique<GlobalDecl>(raw->location, std::unique_ptr<VarDeclStmt>(raw)));
            } else {
                // Wrap free statements in a temporary function so the rest of the pipeline
                // still sees a valid declaration list.
                auto fn = std::make_unique<FunctionDecl>(
                    st->location, Type(TypeKind::Void), "__toplevel__",
                    std::vector<Param>{}, std::move(st));
                unit->declarations.push_back(std::move(fn));
            }
        }
    }
    return unit;
}

} // namespace nz
