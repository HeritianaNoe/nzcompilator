#include "ANTLRFrontend.hpp"
#include "Lexer.hpp"
#include "Parser.hpp"

#include "NZLexer.h"
#include "NZParser.h"
#include <antlr4-runtime.h>

namespace nz {
std::unique_ptr<CompilationUnit> ANTLRFrontend::parse(
    const std::string& source,
    const std::string& filename,
    int fileId
) const {
    // Shadow parse: exercises the generated ANTLR lexer/parser but deliberately
    // does not reject input yet. The current NZ parser still owns diagnostics,
    // error recovery, and construction of the production AST.
    antlr4::ANTLRInputStream input(source);
    NZLexer antlrLexer(&input);
    antlr4::CommonTokenStream tokenStream(&antlrLexer);
    NZParser antlrParser(&tokenStream);
    (void)antlrParser.compilationUnit();

    // Compatibility bridge. Replace this with NZAstBuilder once every NZ
    // construct has a tested ANTLR visitor mapping to the existing AST nodes.
    Lexer legacyLexer(source, fileId);
    Parser legacyParser(legacyLexer);
    return legacyParser.parseCompilationUnit(filename);
}
}
