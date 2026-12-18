// ANTLR AST builder smoke tests. Build only with NZ_ENABLE_ANTLR_FRONTEND.
#include "NZAstBuilder.hpp"
#include "NZLexer.h"
#include "NZParser.h"
#include <antlr4-runtime.h>
#include <cassert>
#include <string>
using namespace nz;

static NZParser::CompilationUnitContext* parseUnit(const std::string& src, NZParser& parser) {
    antlr4::ANTLRInputStream input(src);
    // Note: lexer/parser lifetime must outlive the tree; caller owns them.
    return nullptr; // placeholder – tests use local streams
}

int main() {
    // --- expression precedence ---
    {
        antlr4::ANTLRInputStream input("1 + 2 * 3");
        NZLexer lexer(&input);
        antlr4::CommonTokenStream tokens(&lexer);
        NZParser parser(&tokens);
        auto* tree = parser.expression();
        assert(parser.getNumberOfSyntaxErrors() == 0);
        NZAstBuilder builder;
        auto ast = builder.buildExpression(tree);
        assert(ast && ast->kind == ExprKind::Binary);
        auto* add = static_cast<BinaryExpr*>(ast.get());
        assert(add->op == TokenType::Plus);
        assert(add->right && add->right->kind == ExprKind::Binary);
    }

    // --- nullable / generic type in a full unit ---
    {
        const char* src =
            "class Box<T> {\n"
            "  T? value;\n"
            "  T get() { return value; }\n"
            "}\n"
            "interface Drawable { void draw(); }\n"
            "class Circle extends Box<int> implements Drawable {\n"
            "  void draw() { }\n"
            "}\n"
            "int? n = null;\n"
            "List<string> names = List<string>();\n";
        antlr4::ANTLRInputStream input(src);
        NZLexer lexer(&input);
        antlr4::CommonTokenStream tokens(&lexer);
        NZParser parser(&tokens);
        auto* unitCtx = parser.compilationUnit();
        assert(parser.getNumberOfSyntaxErrors() == 0);
        NZAstBuilder builder;
        auto unit = builder.build(unitCtx, "smoke.nz");
        assert(unit);
        assert(unit->declarations.size() >= 4);
        // First decl should be class Box
        assert(unit->declarations[0]->kind == DeclKind::Class);
        auto* box = static_cast<ClassDecl*>(unit->declarations[0].get());
        assert(box->name == "Box");
        assert(box->typeParams.size() == 1 && box->typeParams[0] == "T");
        // Interface
        assert(unit->declarations[1]->kind == DeclKind::Interface);
        // Circle with extends + implements
        assert(unit->declarations[2]->kind == DeclKind::Class);
        auto* circle = static_cast<ClassDecl*>(unit->declarations[2].get());
        assert(circle->baseClass.find("Box") != std::string::npos);
        assert(!circle->interfaces.empty());
    }

    // --- map literal ---
    {
        antlr4::ANTLRInputStream input("{1: \"a\", 2: \"b\"}");
        NZLexer lexer(&input);
        antlr4::CommonTokenStream tokens(&lexer);
        NZParser parser(&tokens);
        auto* tree = parser.expression();
        assert(parser.getNumberOfSyntaxErrors() == 0);
        NZAstBuilder builder;
        auto ast = builder.buildExpression(tree);
        assert(ast && ast->kind == ExprKind::MapLiteral);
    }

    return 0;
}
