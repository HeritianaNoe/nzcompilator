#include "NZAstBuilder.hpp"
#include <cstdlib>
#include <utility>

namespace nz {
Token NZAstBuilder::tokenOf(antlr4::Token* t) {
    Token out;
    if (!t) return out;
    out.lexeme = t->getText();
    out.line = static_cast<int>(t->getLine());
    out.column = static_cast<int>(t->getCharPositionInLine()) + 1;
    return out;
}
TokenType NZAstBuilder::operatorOf(const std::string& s) {
    if(s=="+") return TokenType::Plus; if(s=="-") return TokenType::Minus;
    if(s=="*") return TokenType::Star; if(s=="/") return TokenType::Slash;
    if(s=="%") return TokenType::Percent; if(s=="||") return TokenType::OrOr;
    if(s=="&&") return TokenType::AndAnd; if(s=="|") return TokenType::BitOr;
    if(s=="^") return TokenType::BitXor; if(s=="&") return TokenType::BitAnd;
    if(s=="==") return TokenType::EqEq; if(s=="!=") return TokenType::NotEq;
    if(s=="<") return TokenType::Lt; if(s=="<=") return TokenType::Le;
    if(s==">") return TokenType::Gt; if(s==">=") return TokenType::Ge;
    if(s=="<<") return TokenType::Shl; if(s==">>") return TokenType::Shr;
    if(s=="!") return TokenType::Not; if(s=="~") return TokenType::BitNot;
    if(s=="++") return TokenType::PlusPlus; if(s=="--") return TokenType::MinusMinus;
    if(s=="=") return TokenType::Assign; if(s=="+=") return TokenType::PlusEq;
    if(s=="-=") return TokenType::MinusEq; if(s=="*=") return TokenType::StarEq;
    if(s=="/=") return TokenType::SlashEq; if(s=="%=") return TokenType::PercentEq;
    if(s=="|=") return TokenType::BitOrEq; if(s=="&=") return TokenType::BitAndEq;
    if(s=="^=") return TokenType::BitXorEq; if(s=="<<=") return TokenType::ShlEq;
    if(s==">>=") return TokenType::ShrEq;
    throw std::runtime_error("Unsupported NZ operator in ANTLR AST builder: " + s);
}
ExprPtr NZAstBuilder::takeExpr(antlr4::tree::ParseTree* node) {
    if (!node) return {};
    auto value = visit(node);
    if (!value.is<Expr*>()) throw std::runtime_error("ANTLR visitor did not produce an NZ expression");
    return ExprPtr(value.as<Expr*>());
}
ExprPtr NZAstBuilder::buildExpression(NZParser::ExpressionContext* c) { return takeExpr(c); }
antlrcpp::Any NZAstBuilder::visitExpression(NZParser::ExpressionContext* c) { return visit(c->assignmentExpr()); }
ExprPtr NZAstBuilder::foldBinary(antlr4::ParserRuleContext* c) {
    if (!c || c->children.empty()) return {};
    ExprPtr lhs = takeExpr(c->children.front());
    for (size_t i=1; i+1<c->children.size(); i+=2) {
        auto* terminal = dynamic_cast<antlr4::tree::TerminalNode*>(c->children[i]);
        if (!terminal) throw std::runtime_error("Malformed binary expression parse tree");
        Token op = tokenOf(terminal->getSymbol());
        ExprPtr rhs = takeExpr(c->children[i+1]);
        lhs = std::make_unique<BinaryExpr>(op, operatorOf(op.lexeme), std::move(lhs), std::move(rhs));
    }
    return lhs;
}
antlrcpp::Any NZAstBuilder::visitLogicalOrExpr(NZParser::LogicalOrExprContext* c){return foldBinary(c).release();}
antlrcpp::Any NZAstBuilder::visitLogicalAndExpr(NZParser::LogicalAndExprContext* c){return foldBinary(c).release();}
antlrcpp::Any NZAstBuilder::visitBitOrExpr(NZParser::BitOrExprContext* c){return foldBinary(c).release();}
antlrcpp::Any NZAstBuilder::visitBitXorExpr(NZParser::BitXorExprContext* c){return foldBinary(c).release();}
antlrcpp::Any NZAstBuilder::visitBitAndExpr(NZParser::BitAndExprContext* c){return foldBinary(c).release();}
antlrcpp::Any NZAstBuilder::visitEqualityExpr(NZParser::EqualityExprContext* c){return foldBinary(c).release();}
antlrcpp::Any NZAstBuilder::visitRelationalExpr(NZParser::RelationalExprContext* c){return foldBinary(c).release();}
antlrcpp::Any NZAstBuilder::visitShiftExpr(NZParser::ShiftExprContext* c){return foldBinary(c).release();}
antlrcpp::Any NZAstBuilder::visitAdditiveExpr(NZParser::AdditiveExprContext* c){return foldBinary(c).release();}
antlrcpp::Any NZAstBuilder::visitMultiplicativeExpr(NZParser::MultiplicativeExprContext* c){return foldBinary(c).release();}
antlrcpp::Any NZAstBuilder::visitAssignmentExpr(NZParser::AssignmentExprContext* c) {
    ExprPtr lhs=takeExpr(c->conditionalExpr());
    if (!c->assignmentExpr()) return lhs.release();
    Token op=tokenOf(c->assignmentOp()->getStart());
    // AssignExpr currently represents compound assignment through its value
    // expression; semantic/codegen retain the historical desugaring contract.
    ExprPtr rhs=takeExpr(c->assignmentExpr());
    if(lhs->kind!=ExprKind::Ident && lhs->kind!=ExprKind::Member && lhs->kind!=ExprKind::Index)
        throw std::runtime_error("Invalid assignment target");
    return static_cast<Expr*>(new AssignExpr(op,std::move(lhs),std::move(rhs)));
}
antlrcpp::Any NZAstBuilder::visitConditionalExpr(NZParser::ConditionalExprContext* c) {
    ExprPtr cond=takeExpr(c->logicalOrExpr());
    if(c->expression().empty()) return cond.release();
    ExprPtr yes=takeExpr(c->expression(0));
    ExprPtr no=takeExpr(c->expression(1));
    return static_cast<Expr*>(new TernaryExpr(tokenOf(c->QUESTION()->getSymbol()),std::move(cond),std::move(yes),std::move(no)));
}
antlrcpp::Any NZAstBuilder::visitUnaryExpr(NZParser::UnaryExprContext* c) {
    if(c->postfixExpr()) return visit(c->postfixExpr());
    Token op=tokenOf(c->children.front() ? dynamic_cast<antlr4::tree::TerminalNode*>(c->children.front())->getSymbol() : nullptr);
    ExprPtr operand=takeExpr(c->unaryExpr());
    return static_cast<Expr*>(new UnaryExpr(op,operatorOf(op.lexeme),std::move(operand)));
}
antlrcpp::Any NZAstBuilder::visitPostfixExpr(NZParser::PostfixExprContext* c) {
    ExprPtr expr=takeExpr(c->primaryExpr());
    for(auto* p:c->postfixPart()) {
        if(p->LPAREN()) {
            std::vector<ExprPtr> args;
            if(p->argumentList()) for(auto* a:p->argumentList()->expression()) args.push_back(takeExpr(a));
            expr=std::make_unique<CallExpr>(tokenOf(p->RPAREN()->getSymbol()),std::move(expr),std::move(args));
        } else if(p->DOT()) {
            Token name=tokenOf(p->IDENTIFIER()->getSymbol());
            expr=std::make_unique<MemberExpr>(name,std::move(expr),name.lexeme);
        } else if(p->LBRACK()) {
            ExprPtr idx=takeExpr(p->expression());
            expr=std::make_unique<IndexExpr>(tokenOf(p->RBRACK()->getSymbol()),std::move(expr),std::move(idx));
        } else {
            Token op=tokenOf(p->getStart());
            auto post=std::make_unique<UnaryExpr>(op,operatorOf(op.lexeme),std::move(expr));
            post->postfix=true; expr=std::move(post);
        }
    }
    return expr.release();
}
antlrcpp::Any NZAstBuilder::visitPrimaryExpr(NZParser::PrimaryExprContext* c) {
    if(c->literal()) return visit(c->literal());
    if(c->arrayLiteral()) return visit(c->arrayLiteral());
    if(c->mapLiteral()) throw std::runtime_error("Map literal AST mapping is not enabled yet");
    if(c->KW_THIS()) return static_cast<Expr*>(new ThisExpr(tokenOf(c->KW_THIS()->getSymbol())));
    if(c->expression()) return visit(c->expression());
    if(c->IDENTIFIER()) {
        Token name=tokenOf(c->IDENTIFIER()->getSymbol());
        if(c->LPAREN()) {
            std::vector<ExprPtr> args;
            if(c->argumentList()) for(auto* a:c->argumentList()->expression()) args.push_back(takeExpr(a));
            auto node=std::make_unique<ConstructExpr>(name,name.lexeme,std::move(args));
            if(c->typeArguments()) for(auto* t:c->typeArguments()->type()) {
                (void)t; throw std::runtime_error("Generic constructor type conversion not implemented");
            }
            return static_cast<Expr*>(node.release());
        }
        return static_cast<Expr*>(new IdentExpr(name,name.lexeme));
    }
    throw std::runtime_error("Unsupported primary expression");
}
antlrcpp::Any NZAstBuilder::visitLiteral(NZParser::LiteralContext* c) {
    Token t=tokenOf(c->getStart());
    LiteralExpr::LitKind k;
    if(c->INT_LITERAL()||c->HEX_LITERAL()||c->BINARY_LITERAL()||c->OCTAL_LITERAL()) k=LiteralExpr::LitKind::Int;
    else if(c->DOUBLE_LITERAL()) k=LiteralExpr::LitKind::Double;
    else if(c->STRING_LITERAL()||c->CHAR_LITERAL()) k=LiteralExpr::LitKind::String;
    else if(c->KW_TRUE()||c->KW_FALSE()) k=LiteralExpr::LitKind::Bool;
    else k=LiteralExpr::LitKind::Null;
    return static_cast<Expr*>(new LiteralExpr(t,k,t.lexeme,false));
}
antlrcpp::Any NZAstBuilder::visitArrayLiteral(NZParser::ArrayLiteralContext* c) {
    std::vector<ExprPtr> elems;
    for(auto* e:c->expression()) elems.push_back(takeExpr(e));
    return static_cast<Expr*>(new ArrayLiteralExpr(tokenOf(c->LBRACK()->getSymbol()),std::move(elems)));
}
}
