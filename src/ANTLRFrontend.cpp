#include "ANTLRFrontend.hpp"
#include "Diagnostics.hpp"
#include "Lexer.hpp"
#include "NZAstBuilder.hpp"
#include "Parser.hpp"
#include "Token.hpp"

#include "NZLexer.h"
#include "NZParser.h"
#include <antlr4-runtime.h>
#include <iostream>
#include <sstream>

namespace nz {

namespace {

/// Collects ANTLR syntax errors and formats them with the NZ Diagnostics style.
class NZErrorListener final : public antlr4::BaseErrorListener {
public:
    explicit NZErrorListener(int fileId) : fileId_(fileId), count_(0) {}

    void syntaxError(antlr4::Recognizer* /*recognizer*/,
                     antlr4::Token* offendingSymbol,
                     size_t line, size_t charPositionInLine,
                     const std::string& msg,
                     std::exception_ptr /*e*/) override {
        ++count_;
        Token at;
        at.file   = fileId_;
        at.line   = static_cast<int>(line);
        at.column = static_cast<int>(charPositionInLine) + 1;
        if (offendingSymbol) {
            at.lexeme = offendingSymbol->getText();
            if (at.lexeme == "<EOF>") at.lexeme.clear();
        }
        // Make the message clearer for common cases
        std::string clear = msg;
        if (msg.find("missing") != std::string::npos && msg.find("';") != std::string::npos)
            clear = "expected ';' after statement or declaration";
        else if (msg.find("mismatched input") != std::string::npos)
            clear = "unexpected token" + (at.lexeme.empty() ? "" : " '" + at.lexeme + "'") +
                    " — check brackets, parentheses, or keywords";
        else if (msg.find("no viable alternative") != std::string::npos)
            clear = "cannot parse this construct — check syntax near here";
        else if (msg.find("extraneous input") != std::string::npos)
            clear = "extraneous token" + (at.lexeme.empty() ? "" : " '" + at.lexeme + "'") +
                    " — remove it or fix the surrounding syntax";

        std::cerr << Diagnostics::format(at, "error", clear) << "\n";
    }

    int count() const { return count_; }

private:
    int fileId_;
    int count_;
};

} // namespace

std::unique_ptr<CompilationUnit> ANTLRFrontend::parse(
    const std::string& source,
    const std::string& filename,
    int fileId
) const {
#if defined(NZ_USE_ANTLR_AST) && NZ_USE_ANTLR_AST
    antlr4::ANTLRInputStream input(source);
    NZLexer lexer(&input);
    antlr4::CommonTokenStream tokens(&lexer);

    NZErrorListener listener(fileId);
    lexer.removeErrorListeners();
    lexer.addErrorListener(&listener);
    NZParser parser(&tokens);
    parser.removeErrorListeners();
    parser.addErrorListener(&listener);
    parser.setErrorHandler(std::make_shared<antlr4::DefaultErrorStrategy>());

    NZParser::CompilationUnitContext* tree = parser.compilationUnit();
    if (listener.count() > 0)
        return nullptr;

    try {
        NZAstBuilder builder;
        return builder.build(tree, filename);
    } catch (const std::exception& ex) {
        Token at;
        at.file = fileId;
        at.line = 1;
        at.column = 1;
        std::cerr << Diagnostics::format(at, "error",
            std::string("AST construction failed: ") + ex.what()) << "\n";
        return nullptr;
    }
#else
    // Shadow parse only (grammar exercise) then fall back to legacy parser.
    antlr4::ANTLRInputStream input(source);
    NZLexer antlrLexer(&input);
    antlr4::CommonTokenStream tokenStream(&antlrLexer);
    NZParser antlrParser(&tokenStream);
    NZErrorListener shadowListener(fileId);
    antlrParser.removeErrorListeners();
    antlrParser.addErrorListener(&shadowListener);
    (void)antlrParser.compilationUnit();
    // Even in shadow mode, surface clear syntax messages if ANTLR found issues
    // but still let the legacy parser own the AST for production stability.
    Lexer legacyLexer(source, fileId);
    Parser legacyParser(legacyLexer);
    return legacyParser.parseCompilationUnit(filename);
#endif
}

} // namespace nz
