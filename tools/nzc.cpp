/**
 * nzc – .nz compiler driver
 *
 * Usage:
 *   nzc input.nz [-o output] [--emit-ir] [--emit-obj] [-run]
 */
#include "Lexer.hpp"
#include "Parser.hpp"
#include "SemanticAnalyzer.hpp"
#include "Codegen.hpp"

#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <cstdlib>
#include <filesystem>

using namespace nz;
namespace fs = std::filesystem;

static std::string readFile(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot open " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static void usage(const char* argv0) {
    std::cerr << "Usage: " << argv0 << " <input.nz> [options]\n"
              << "  -o <file>     Output executable name (default: a.out)\n"
              << "  --emit-ir     Write LLVM IR to <name>.ll\n"
              << "  --emit-obj    Write object file <name>.o\n"
              << "  -run          Compile and run immediately\n"
              << "  -h, --help    Show this help\n";
}

int main(int argc, char** argv) {
    if (argc < 2) {
        usage(argv[0]);
        return 1;
    }

    std::string inputPath;
    std::string outputName = "a.out";
    bool emitIR = false;
    bool emitObj = false;
    bool runAfter = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            usage(argv[0]);
            return 0;
        } else if (arg == "-o" && i + 1 < argc) {
            outputName = argv[++i];
        } else if (arg == "--emit-ir") {
            emitIR = true;
        } else if (arg == "--emit-obj") {
            emitObj = true;
        } else if (arg == "-run") {
            runAfter = true;
        } else if (arg[0] != '-') {
            inputPath = arg;
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return 1;
        }
    }

    if (inputPath.empty()) {
        usage(argv[0]);
        return 1;
    }

    try {
        std::string source = readFile(inputPath);
        std::cout << "[nzc] Parsing " << inputPath << "...\n";

        Lexer lexer(source);
        Parser parser(lexer);
        auto unit = parser.parseCompilationUnit(inputPath);
        if (!unit) {
            std::cerr << "Parse failed\n";
            return 1;
        }

        std::cout << "[nzc] Semantic analysis...\n";
        SemanticAnalyzer sema;
        if (!sema.analyze(*unit)) {
            for (const auto& e : sema.errors()) {
                if (e.message.find("[note]") == std::string::npos)
                    std::cerr << e.toString() << "\n";
            }
            // continue even with soft errors for demo
        }

        std::cout << "[nzc] Generating LLVM IR...\n";
        Codegen cg("nz_module");
        if (!cg.generate(*unit)) {
            std::cerr << "Code generation failed\n";
            return 1;
        }

        std::string base = outputName;
        if (base.size() > 2 && base.substr(base.size() - 2) == ".o")
            base = base.substr(0, base.size() - 2);
        if (base.size() > 3 && base.substr(base.size() - 3) == ".ll")
            base = base.substr(0, base.size() - 3);

        std::string irFile = base + ".ll";
        std::string objFile = base + ".o";
        std::string exeFile = outputName;

        if (emitIR || true) { // always emit IR for now
            cg.emitIR(irFile);
            std::cout << "[nzc] Wrote " << irFile << "\n";
        }

        // Link with runtime via clang
        // First compile runtime if needed
        std::string runtimeSrc = "runtime/nz_runtime.c";
        std::string runtimeObj = "runtime/nz_runtime.o";

        // Try to find runtime relative to binary or cwd
        std::vector<std::string> runtimeCandidates = {
            "runtime/nz_runtime.c",
            "../runtime/nz_runtime.c",
            "nz_runtime.c"
        };
        std::string foundRuntime;
        for (auto& c : runtimeCandidates) {
            if (fs::exists(c)) { foundRuntime = c; break; }
        }

        std::string cmd;
        if (!foundRuntime.empty()) {
            cmd = "clang-18 -c " + foundRuntime + " -o " + runtimeObj + " 2>/dev/null || clang -c " + foundRuntime + " -o " + runtimeObj;
            std::cout << "[nzc] Compiling runtime...\n";
            if (std::system(cmd.c_str()) != 0) {
                std::cerr << "Failed to compile runtime\n";
                return 1;
            }
        }

        // Compile IR to object then link
        std::cout << "[nzc] Compiling IR to object...\n";
        cmd = "clang-18 -c " + irFile + " -o " + objFile + " 2>/dev/null || clang -c " + irFile + " -o " + objFile;
        if (std::system(cmd.c_str()) != 0) {
            std::cerr << "Failed to compile IR\n";
            return 1;
        }

        if (emitObj) {
            std::cout << "[nzc] Wrote " << objFile << "\n";
        }

        std::cout << "[nzc] Linking executable " << exeFile << "...\n";
        cmd = "clang-18 " + objFile + " " + runtimeObj + " -o " + exeFile + " 2>/dev/null || clang " + objFile + " " + runtimeObj + " -o " + exeFile;
        if (std::system(cmd.c_str()) != 0) {
            // try without runtime
            cmd = "clang-18 " + objFile + " -o " + exeFile + " 2>/dev/null || clang " + objFile + " -o " + exeFile;
            if (std::system(cmd.c_str()) != 0) {
                std::cerr << "Link failed\n";
                return 1;
            }
        }

        std::cout << "[nzc] Success → " << exeFile << "\n";

        if (runAfter) {
            std::cout << "[nzc] Running...\n";
            std::string runCmd = "./" + exeFile;
            return std::system(runCmd.c_str());
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
}
