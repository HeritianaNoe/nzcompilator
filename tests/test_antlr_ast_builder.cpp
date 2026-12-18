// Optional ANTLR AST builder smoke test. Build only with NZ_ENABLE_ANTLR_FRONTEND.
#include "NZAstBuilder.hpp"
#include "NZLexer.h"
#include "NZParser.h"
#include <antlr4-runtime.h>
#include <cassert>
using namespace nz;
int main() {
    antlr4::ANTLRInputStream input("1 + 2 * 3");
    NZLexer lexer(&input);
    antlr4::CommonTokenStream tokens(&lexer);
    NZParser parser(&tokens);
    auto* tree=parser.expression();
    assert(parser.getNumberOfSyntaxErrors()==0);
    NZAstBuilder builder;
    auto ast=builder.buildExpression(tree);
    assert(ast && ast->kind==ExprKind::Binary);
    auto* add=static_cast<BinaryExpr*>(ast.get());
    assert(add->op==TokenType::Plus);
    assert(add->right && add->right->kind==ExprKind::Binary);
}
