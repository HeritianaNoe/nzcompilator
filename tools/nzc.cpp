/**
 * nzc - .nz compiler driver (Linux / macOS / Windows)
 *
 * Usage:
 *   nzc input.nz [-o output] [--emit-ir] [--emit-obj] [-run]
 *
 * Pipeline: .nz -> LLVM IR (.ll) -> clang -> native executable (.exe on Windows)
 * Requires `clang` (LLVM 18) on PATH, or the NZ_CLANG environment variable.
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
#include <system_error>

#ifdef _WIN32
// Declared by hand to avoid pulling <windows.h> (its macros clash with our enums).
extern "C" __declspec(dllimport) unsigned long __stdcall
GetModuleFileNameW(void* module, wchar_t* filename, unsigned long size);
#endif

using namespace nz;
namespace fs = std::filesystem;

#ifdef _WIN32
static constexpr bool kWindows = true;
#else
static constexpr bool kWindows = false;
#endif

static std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static void usage(const char* argv0) {
    std::cerr << "Usage: " << argv0 << " <input.nz> [options]\n"
              << "  -o <file>     Output executable name (default: a.out, a.exe on Windows)\n"
              << "  --emit-ir     Write LLVM IR to <n>.ll\n"
              << "  --emit-obj    Keep object file <n>.o\n"
              << "  -run          Compile and run immediately\n"
              << "  -h, --help    Show this help\n"
              << "Environment: NZ_CLANG=<path to clang>  NZ_RUNTIME=<path to nz_runtime.c>\n";
}

// Directory containing the nzc executable.
static fs::path exeDir(const char* argv0) {
    std::error_code ec;
#ifdef _WIN32
    wchar_t buf[4096];
    unsigned long n = GetModuleFileNameW(nullptr, buf, 4096);
    if (n > 0 && n < 4096) return fs::path(std::wstring(buf, n)).parent_path();
#else
    fs::path p = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) return p.parent_path();
#endif
    return fs::absolute(argv0, ec).parent_path();
}

static std::string quote(const fs::path& p) { return "\"" + p.string() + "\""; }
static std::string quote(const std::string& s) { return "\"" + s + "\""; }

// Run a shell command. cmd.exe needs the whole line wrapped in one extra pair of quotes.
static int runCmd(const std::string& cmd) {
    if (kWindows) return std::system(("\"" + cmd + "\"").c_str());
    return std::system(cmd.c_str());
}

static bool commandWorks(const std::string& exe) {
    const char* sink = kWindows ? " --version >NUL 2>&1" : " --version >/dev/null 2>&1";
    return runCmd(exe + sink) == 0;
}

// Locate the clang executable used for the last stages (IR -> object -> exe).
static std::string findClang(const fs::path& binDir) {
    if (const char* env = std::getenv("NZ_CLANG")) return quote(std::string(env));
    std::vector<std::string> candidates;
    std::error_code ec;
    for (const char* name : {"clang.exe", "clang"})
        if (fs::exists(binDir / name, ec)) candidates.push_back(quote(binDir / name));
    if (kWindows) {
        candidates.push_back("clang");
        candidates.push_back(quote(std::string("C:\\Program Files\\LLVM\\bin\\clang.exe")));
    } else {
        candidates.push_back("clang-18");
        candidates.push_back("clang");
    }
    for (auto& c : candidates)
        if (commandWorks(c)) return c;
    return "";
}

static fs::path findRuntime(const fs::path& binDir) {
    std::error_code ec;
    if (const char* env = std::getenv("NZ_RUNTIME")) {
        if (fs::exists(env, ec)) return env;
    }
    std::vector<fs::path> candidates = {
        binDir / "runtime" / "nz_runtime.c",
        binDir / ".." / "runtime" / "nz_runtime.c",
        binDir / ".." / ".." / "runtime" / "nz_runtime.c",
        fs::path("runtime") / "nz_runtime.c",
        fs::path("..") / "runtime" / "nz_runtime.c",
    };
    for (auto& c : candidates)
        if (fs::exists(c, ec)) return fs::weakly_canonical(c, ec);
    return {};
}

int main(int argc, char** argv) {
    if (argc < 2) {
        usage(argv[0]);
        return 1;
    }

    std::string inputPath;
    std::string outputName;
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
            // IR is always written; flag kept for compatibility
        } else if (arg == "--emit-obj") {
            emitObj = true;
        } else if (arg == "-run") {
            runAfter = true;
        } else if (!arg.empty() && arg[0] != '-') {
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

    // Default output name; on Windows the executable always ends with .exe
    if (outputName.empty()) outputName = kWindows ? "a.exe" : "a.out";
    fs::path exePath(outputName);
    if (kWindows && exePath.extension() != ".exe") exePath += ".exe";

    // Base name for intermediate files (strip a known extension only)
    fs::path basePath(outputName);
    {
        std::string ext = basePath.extension().string();
        if (ext == ".exe" || ext == ".o" || ext == ".obj" || ext == ".ll")
            basePath.replace_extension("");
    }
    fs::path irFile = basePath; irFile += ".ll";
    fs::path objFile = basePath; objFile += kWindows ? ".obj" : ".o";
    fs::path rtObj = basePath; rtObj += kWindows ? "_rt.obj" : "_rt.o";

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

        cg.emitIR(irFile.string());
        std::cout << "[nzc] Wrote " << irFile.string() << "\n";

        fs::path binDir = exeDir(argv[0]);
        std::string clang = findClang(binDir);
        if (clang.empty()) {
            std::cerr << "Error: clang not found. Install LLVM 18 (https://github.com/llvm/llvm-project/releases)\n"
                         "       and add its bin directory to PATH, or set NZ_CLANG.\n"
                         "       The LLVM IR was written to " << irFile.string() << "\n";
            return 1;
        }

        fs::path runtimeSrc = findRuntime(binDir);
        if (runtimeSrc.empty()) {
            std::cerr << "Error: runtime/nz_runtime.c not found (looked next to nzc and in ./runtime).\n"
                         "       Set NZ_RUNTIME=<path to nz_runtime.c>.\n";
            return 1;
        }

        std::cout << "[nzc] Compiling runtime...\n";
        if (runCmd(clang + " -O2 -c " + quote(runtimeSrc) + " -o " + quote(rtObj)) != 0) {
            std::cerr << "Failed to compile runtime\n";
            return 1;
        }

        std::cout << "[nzc] Compiling IR to object...\n";
        if (runCmd(clang + " -O2 -Wno-override-module -c " + quote(irFile) + " -o " + quote(objFile)) != 0) {
            std::cerr << "Failed to compile IR\n";
            return 1;
        }

        std::cout << "[nzc] Linking executable " << exePath.string() << "...\n";
        if (runCmd(clang + " " + quote(objFile) + " " + quote(rtObj) + " -o " + quote(exePath)) != 0) {
            std::cerr << "Link failed\n";
            return 1;
        }

        std::error_code ec;
        fs::remove(rtObj, ec);
        if (!emitObj) fs::remove(objFile, ec);
        else std::cout << "[nzc] Kept " << objFile.string() << "\n";

        std::cout << "[nzc] Success -> " << exePath.string() << "\n";

        if (runAfter) {
            std::cout << "[nzc] Running...\n";
            fs::path abs = fs::absolute(exePath, ec);
            return runCmd(quote(abs));
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
}
