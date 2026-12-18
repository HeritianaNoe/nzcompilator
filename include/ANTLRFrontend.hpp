#pragma once
#include "AST.hpp"
#include <memory>
#include <string>

namespace nz {
// Transitional dual-parse frontend. ANTLR4 builds a parse tree while the
// established NZ parser remains authoritative for AST construction/diagnostics.
// This keeps the LLVM/semantic pipeline stable during grammar parity work.
class ANTLRFrontend {
public:
    std::unique_ptr<CompilationUnit> parse(
        const std::string& source,
        const std::string& filename = {},
        int fileId = 0
    ) const;
};
}
