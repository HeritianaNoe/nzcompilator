#pragma once
#include "AST.hpp"
#include "NZParserBaseVisitor.h"
#include <stdexcept>
#include <string>
#include <vector>

namespace nz {

/// Complete ANTLR parse-tree → NZ C++ AST builder.
/// Maps every production in NZParser.g4 onto the existing nodes in AST.hpp:
/// types (nullable, arrays, generics), expressions, statements, and declarations
/// (functions, classes with inheritance, interfaces, structs, enums, fields, ctors).
/// Ownership: raw pointers travel inside antlrcpp::Any and are adopted by the parent.
class NZAstBuilder final : public NZParserBaseVisitor {
public:
    /// Build a full compilation unit (declarations + top-level statements as GlobalInit markers).
    std::unique_ptr<CompilationUnit> build(NZParser::CompilationUnitContext* ctx,
                                           const std::string& filename = "");

    ExprPtr buildExpression(NZParser::ExpressionContext* ctx);

    // ---- Expressions ----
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
    antlrcpp::Any visitMapLiteral(NZParser::MapLiteralContext*) override;

    // ---- Statements (labelled alternatives) ----
    antlrcpp::Any visitBlockStatement(NZParser::BlockStatementContext*) override;
    antlrcpp::Any visitVariableStatement(NZParser::VariableStatementContext*) override;
    antlrcpp::Any visitIfStatement(NZParser::IfStatementContext*) override;
    antlrcpp::Any visitWhileStatement(NZParser::WhileStatementContext*) override;
    antlrcpp::Any visitDoWhileStatement(NZParser::DoWhileStatementContext*) override;
    antlrcpp::Any visitForStatement(NZParser::ForStatementContext*) override;
    antlrcpp::Any visitSwitchStatement(NZParser::SwitchStatementContext*) override;
    antlrcpp::Any visitReturnStatement(NZParser::ReturnStatementContext*) override;
    antlrcpp::Any visitTryStatement(NZParser::TryStatementContext*) override;
    antlrcpp::Any visitThrowStatement(NZParser::ThrowStatementContext*) override;
    antlrcpp::Any visitBreakStatement(NZParser::BreakStatementContext*) override;
    antlrcpp::Any visitContinueStatement(NZParser::ContinueStatementContext*) override;
    antlrcpp::Any visitExpressionStatement(NZParser::ExpressionStatementContext*) override;
    antlrcpp::Any visitEmptyStatement(NZParser::EmptyStatementContext*) override;
    antlrcpp::Any visitBlock(NZParser::BlockContext*) override;

private:
    static Token tokenOf(antlr4::Token* t);
    static TokenType operatorOf(const std::string& s);
    static AccessLevel accessOf(NZParser::AccessModifierContext* ctx);

    Type buildType(NZParser::TypeContext* ctx);
    std::vector<std::string> buildTypeParams(NZParser::TypeParametersContext* ctx);
    std::vector<Type> buildTypeArgs(NZParser::TypeArgumentsContext* ctx);
    std::vector<Param> buildParams(NZParser::ParameterListContext* ctx);
    StmtPtr takeStmt(antlr4::tree::ParseTree* node);
    ExprPtr takeExpr(antlr4::tree::ParseTree* node);
    ExprPtr foldBinary(antlr4::ParserRuleContext* c);
    DeclPtr buildFunctionDecl(NZParser::FunctionDeclContext* ctx,
                              AccessLevel access = AccessLevel::Public,
                              bool isStatic = false, bool isOverride = false);
    DeclPtr buildClassMember(NZParser::ClassMemberContext* ctx, const std::string& className);
    DeclPtr buildDeclaration(NZParser::DeclarationContext* ctx);
    StmtPtr buildVariableDeclAsStmt(NZParser::VariableDeclContext* ctx);
    std::string qualifiedNameText(NZParser::QualifiedNameContext* ctx);
};

} // namespace nz
