#pragma once
#include "AST.hpp"
#include <memory>
#include <string>

namespace nz {

/// ANTLR4-powered frontend.
/// When NZ_USE_ANTLR_AST=1 (default under NZ_ENABLE_ANTLR_FRONTEND) the complete
/// NZAstBuilder converts the parse tree into the production AST. Syntax errors
/// are reported with file:line:col + caret via Diagnostics. The legacy Lexer/Parser
/// remain available as a fallback (NZ_USE_ANTLR_AST=0) during migration.
class ANTLRFrontend {
public:
    /// Parse source into a CompilationUnit.
    /// Returns nullptr on unrecoverable syntax error (diagnostics already printed).
    std::unique_ptr<CompilationUnit> parse(
        const std::string& source,
        const std::string& filename = {},
        int fileId = 0
    ) const;
};

} // namespace nz
