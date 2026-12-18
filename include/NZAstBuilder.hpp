#pragma once
#include "AST.hpp"
#include "NZParserBaseVisitor.h"
#include <stdexcept>

namespace nz {
// ANTLR parse-tree -> existing NZ expression AST adapter.
// Ownership is transferred through raw pointers inside antlrcpp::Any and
// immediately wrapped by the parent node. Never retain a returned raw pointer.
class NZAstBuilder final : public NZParserBaseVisitor {
public:
    ExprPtr buildExpression(NZParser::ExpressionContext* ctx);

    antlrcpp::Any visitExpression(NZParser::ExpressionContext*) override;
    antlrcpp::Any visitAssignmentExpr(NZParser::AssignmentExprContext*) override;
    antlrcpp::Any visitConditionalExpr(NZParser::ConditionalExprContext*) override;
    antlrcpp::Any visitLogicalOrExpr(NZParser::LogicalOrExprContext*) override;
    antlrcpp::Any visitLogicalAndExpr(NZParser::LogicalAndExprContext*) override;
    antlrcpp::Any visitBitOrExpr(NZParser::BitOrExprContext*) override;
    antlrcpp::Any visitBitXorExpr(NZParser::BitXorExprContext*) override;
    antlrcpp::Any visitBitAndExpr(NZParser::BitAndExprContext*) override;
    antlrcpp::Any visitEqualityExpr(NZParser::EqualityExprContext*) override;
    antlrcpp::Any visitRelationalExpr(NZParser::RelationalExprContext*) override;
    antlrcpp::Any visitShiftExpr(NZParser::ShiftExprContext*) override;
    antlrcpp::Any visitAdditiveExpr(NZParser::AdditiveExprContext*) override;
    antlrcpp::Any visitMultiplicativeExpr(NZParser::MultiplicativeExprContext*) override;
    antlrcpp::Any visitUnaryExpr(NZParser::UnaryExprContext*) override;
    antlrcpp::Any visitPostfixExpr(NZParser::PostfixExprContext*) override;
    antlrcpp::Any visitPrimaryExpr(NZParser::PrimaryExprContext*) override;
    antlrcpp::Any visitLiteral(NZParser::LiteralContext*) override;
    antlrcpp::Any visitArrayLiteral(NZParser::ArrayLiteralContext*) override;

private:
    static Token tokenOf(antlr4::Token*);
    static TokenType operatorOf(const std::string&);
    ExprPtr takeExpr(antlr4::tree::ParseTree*);
    ExprPtr foldBinary(antlr4::ParserRuleContext*);
};
}
