/**
 * nzc - .nz compiler driver (Linux / macOS / Windows)
 *
 * Usage:
 *   nzc input.nz [-o output] [--emit-ir] [--emit-obj] [-run]
 *   nzc --version
 *
 * Pipeline: .nz -> LLVM IR (.ll) -> clang -> native executable (.exe on Windows)
 * Requires `clang` (LLVM 18) on PATH, or the NZ_CLANG environment variable.
 *
 * Version: 0.1.0.0
 */
#define NZC_VERSION "0.1.0.0"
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
#include <algorithm>
#include <map>
#include <set>
#ifndef _WIN32
#include <sys/wait.h>
#endif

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


// ---------------------------------------------------------------------------
// Multi-file programs: `import "path/file.nz";`
//   * the path is relative to the file that contains the import (".nz" optional)
//   * a file is loaded once, even if several files import it
//   * circular imports and duplicate top-level names are errors
//   * imported declarations are merged in front of the importing file's own
//   * only the entry file (main.nz) may define main()
// ---------------------------------------------------------------------------
struct UnitLoader {
    std::set<std::string> done;
    std::vector<std::string> stack;
    std::map<std::string, std::string> declaredIn;   // top-level name -> file
    std::vector<DeclPtr> decls;
    fs::path installDir;                             // where nzc lives: fallback for lib/*.nz

    static const char* declName(Decl* d, std::string& out) {
        switch (d->kind) {
            case DeclKind::Class:     out = static_cast<ClassDecl*>(d)->name; return "class";
            case DeclKind::Struct:    out = static_cast<StructDecl*>(d)->name; return "struct";
            case DeclKind::Interface: out = static_cast<InterfaceDecl*>(d)->name; return "interface";
            case DeclKind::Function:  out = static_cast<FunctionDecl*>(d)->name; return "function";
            case DeclKind::Global:    out = static_cast<GlobalDecl*>(d)->var->name; return "variable";
            default: return nullptr;
        }
    }

    bool usesDateTime = false;                       // auto-import lib/datetime.nz

    bool loadDateTime() {
        if (!usesDateTime) return true;
        for (const char* n : {"Date", "Time", "DateTime"})
            if (declaredIn.count(n)) return true;    // user-defined types win
        std::error_code ec;
        for (const auto& root : {installDir, installDir / "..", installDir / ".." / ".."})
            if (fs::exists(root / "lib" / "datetime.nz", ec))
                return load(root / "lib" / "datetime.nz", false, true);
        std::cerr << "[nzc] error: lib/datetime.nz not found next to nzc\n";
        return false;
    }

    bool load(const fs::path& file, bool entry, bool imported) {
        std::error_code ec;
        const std::string key = fs::weakly_canonical(file, ec).string();

        if (std::find(stack.begin(), stack.end(), key) != stack.end()) {
            std::cerr << "[nzc] error: circular import: ";
            for (auto& f : stack) std::cerr << fs::path(f).filename().string() << " -> ";
            std::cerr << file.filename().string() << "\n";
            return false;
        }
        if (done.count(key)) return true;   // already loaded (diamond import)

        std::cout << "[nzc] " << (imported ? "Importing " : "Parsing ") << file.string() << "...\n";
        stack.push_back(key);

        std::string source = readFile(file.string());
        if (file.filename() != "datetime.nz") {
            Lexer scan(source);
            for (Token t = scan.nextToken(); t.type != TokenType::Eof && t.type != TokenType::Error; t = scan.nextToken())
                if (t.type == TokenType::Ident && (t.lexeme == "Date" || t.lexeme == "Time" || t.lexeme == "DateTime"))
                    usesDateTime = true;
        }
        Lexer lexer(source);
        Parser parser(lexer);
        auto unit = parser.parseCompilationUnit(file.string());
        if (!unit) {
            std::cerr << "Parse failed: " << file.string() << "\n";
            return false;
        }

        // 1. imports first (depth-first), so their declarations come before ours
        for (auto& d : unit->declarations) {
            if (d->kind != DeclKind::Import) continue;
            auto* imp = static_cast<ImportDecl*>(d.get());
            fs::path target;
            std::error_code ec2;
            if (imp->isPackageStyle) {
                // import nz.math;  →  lib/nz/math.nz  or  lib/math.nz
                std::string pkg = imp->path;
                for (char& c : pkg) if (c == '.') c = '/';
                bool found = false;
                for (const auto& root : {installDir, installDir / "..", installDir / ".." / "..", file.parent_path()}) {
                    fs::path cand1 = root / "lib" / (pkg + ".nz");
                    fs::path cand2 = root / "lib" / pkg / "main.nz";
                    if (fs::exists(cand1, ec2)) { target = cand1; found = true; break; }
                    if (fs::exists(cand2, ec2)) { target = cand2; found = true; break; }
                    fs::path cand3 = root / (pkg + ".nz");
                    if (fs::exists(cand3, ec2)) { target = cand3; found = true; break; }
                }
                if (!found) {
                    std::cerr << file.string() << ":" << imp->location.line
                              << ": error: cannot find package \"" << imp->path
                              << "\" (looked for lib/" << pkg << ".nz)\n";
                    return false;
                }
            } else {
                target = fs::path(imp->path);
                if (target.extension() != ".nz") target += ".nz";
                if (target.is_relative()) {
                    const fs::path rel = target;
                    target = file.parent_path() / rel;
                    if (!fs::exists(target, ec2) && !rel.empty() && *rel.begin() == "lib") {
                        for (const auto& root : {installDir, installDir / "..", installDir / ".." / ".."}) {
                            if (fs::exists(root / rel, ec2)) { target = root / rel; break; }
                        }
                    }
                }
            }
            if (!fs::exists(target, ec2)) {
                std::cerr << file.string() << ":" << imp->location.line
                          << ": error: cannot find imported file \"" << imp->path << "\" (looked for "
                          << target.string() << ")\n";
                return false;
            }
            if (!load(target, false, true)) return false;
        }

        // 2. this file's own declarations
        for (auto& d : unit->declarations) {
            if (d->kind == DeclKind::Import || d->kind == DeclKind::Package) continue;
            std::string name;
            const char* what = declName(d.get(), name);
            if (what) {
                if (name == "main" && !entry) {
                    std::cerr << "[nzc] warning: main() in imported file " << file.string()
                              << " is ignored (only the entry file has a main)\n";
                    continue;
                }
                auto prev = declaredIn.find(name);
                if (prev != declaredIn.end()) {
                    std::cerr << file.string() << ":" << d->location.line << ": error: " << what << " '" << name
                              << "' is already defined in " << prev->second << "\n";
                    return false;
                }
                declaredIn[name] = file.string();
            }
            decls.push_back(std::move(d));
        }

        done.insert(key);
        stack.pop_back();
        return true;
    }
};

static void usage(const char* argv0) {
    std::cerr << "Usage: " << argv0 << " [main.nz | <dir>] [options]\n"
              << "  -o <file>     Output executable name (default: a.out, a.exe on Windows)\n"
              << "  --emit-ir     Write LLVM IR to <n>.ll\n"
              << "  --emit-obj    Keep object file <n>.o\n"
              << "  --target <t>  Target triple, e.g. x86_64-w64-windows-gnu (cross-compile)\n"
              << "  -run          Compile and run immediately\n"
              << "  --version     Print version (" NZC_VERSION ") and exit\n"
              << "  -h, --help    Show this help\n"
              << "Environment: NZ_TOOLCHAIN=<dir> NZ_CLANG=<clang>  NZ_RUNTIME=<nz_runtime.c>  NZ_TARGET=<triple>\n"
              << "The toolchain zip (llvm-mingw) unpacked in <nzc dir>/toolchain is used automatically on\n"
              << "Windows, so no LLVM / Visual Studio installation is required.\n"
              << "Config: nzc.json (optional) next to the entry file or in the install dir.\n";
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


struct Toolchain {
    std::string clang;   // command line prefix (quoted)
    std::string triple;  // "" = host default
    bool bundled = false;
};

static bool isWindowsTriple(const std::string& t) {
    return t.find("windows") != std::string::npos || t.find("mingw") != std::string::npos;
}

// Resolution order: NZ_CLANG, bundled llvm-mingw (Windows host), system clang.
static Toolchain findToolchain(const fs::path& binDir, const std::string& requestedTriple) {
    Toolchain tc;
    tc.triple = requestedTriple;
    std::error_code ec;
    if (const char* env = std::getenv("NZ_CLANG")) {
        tc.clang = quote(std::string(env));
        return tc;
    }
    if (kWindows) {
        // Toolchain zip (llvm-mingw: clang + lld) unpacked as "toolchain\\" next to nzc.exe,
        // one level up, or anywhere pointed to by NZ_TOOLCHAIN.
        std::vector<fs::path> roots;
        if (const char* r = std::getenv("NZ_TOOLCHAIN")) roots.push_back(r);
        roots.push_back(binDir / "toolchain");
        roots.push_back(binDir / ".." / "toolchain");
        for (auto& root : roots) {
            fs::path bundled = root / "bin" / "x86_64-w64-mingw32-clang.exe";
            if (fs::exists(bundled, ec)) {
                tc.clang = quote(bundled);
                tc.bundled = true;
                if (tc.triple.empty()) tc.triple = "x86_64-w64-windows-gnu";
                return tc;
            }
        }
    }
    tc.clang = findClang(binDir);
    return tc;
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
    std::string inputPath;
    std::string outputName;
    std::string targetTriple;
    if (const char* t = std::getenv("NZ_TARGET")) targetTriple = t;
    bool emitObj = false;
    bool runAfter = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            usage(argv[0]);
            return 0;
        } else if (arg == "--version" || arg == "-v") {
            std::cout << "nzc " << NZC_VERSION << "\n";
            return 0;
        } else if (arg == "-o" && i + 1 < argc) {
            outputName = argv[++i];
        } else if (arg == "--target" && i + 1 < argc) {
            targetTriple = argv[++i];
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

    // Entry point rule: a program always starts from main.nz.
    //   nzc              -> ./main.nz
    //   nzc <dir>        -> <dir>/main.nz
    //   nzc other.nz     -> accepted, with a warning
    if (inputPath.empty()) inputPath = "main.nz";
    {
        std::error_code ec;
        if (fs::is_directory(inputPath, ec)) {
            inputPath = (fs::path(inputPath) / "main.nz").string();
        }
        if (!fs::exists(inputPath, ec)) {
            std::cerr << "[nzc] error: entry file not found: " << inputPath
                      << " (a .nz program starts from main.nz)\n";
            return 1;
        }
        if (fs::path(inputPath).filename() != "main.nz") {
            std::cerr << "[nzc] warning: the entry file of a .nz program should be named main.nz ("
                      << inputPath << ")\n";
        }
    }

    // Resolve the toolchain first: it decides the target (and so the .exe suffix).
    fs::path binDir = exeDir(argv[0]);
    Toolchain tc = findToolchain(binDir, targetTriple);
    const bool winTarget = tc.triple.empty() ? kWindows : isWindowsTriple(tc.triple);

    if (outputName.empty()) outputName = winTarget ? "a.exe" : "a.out";
    fs::path exePath(outputName);
    if (winTarget && exePath.extension() != ".exe") exePath += ".exe";

    // Base name for intermediate files (strip a known extension only)
    fs::path basePath(outputName);
    {
        std::string ext = basePath.extension().string();
        if (ext == ".exe" || ext == ".o" || ext == ".obj" || ext == ".ll")
            basePath.replace_extension("");
    }
    fs::path irFile = basePath; irFile += ".ll";
    fs::path objFile = basePath; objFile += ".o";
    fs::path rtObj = basePath; rtObj += "_rt.o";
    const std::string targetFlag = tc.triple.empty() ? "" : " --target=" + tc.triple;

    try {
        UnitLoader loader;
        loader.installDir = binDir;
        if (!loader.load(inputPath, true, false) || !loader.loadDateTime()) return 1;
        auto unit = std::make_unique<CompilationUnit>();
        unit->filename = inputPath;
        unit->declarations = std::move(loader.decls);

        std::cout << "[nzc] Semantic analysis...\n";
        SemanticAnalyzer sema;
        if (!sema.analyze(*unit)) {
            for (const auto& e : sema.errors()) {
                if (e.message.find("[note]") == std::string::npos)
                    std::cerr << e.toString() << "\n";
            }
            for (const auto& e : sema.errors())
                if (e.message.find("[note]") == std::string::npos) return 1;
        }

        std::cout << "[nzc] Generating LLVM IR...\n";
        Codegen cg("nz_module");
        if (!tc.triple.empty()) cg.setTargetTriple(tc.triple);
        if (!cg.generate(*unit)) {
            std::cerr << "Code generation failed\n";
            return 1;
        }

        cg.emitIR(irFile.string());
        std::cout << "[nzc] Wrote " << irFile.string() << "\n";

        std::string clang = tc.clang;
        if (clang.empty()) {
            std::cerr << "Error: no clang/lld found. Unzip nzc-toolchain-windows-x64.zip next to nzc.exe (creates .\\toolchain),\n"
                         "       or install clang and add it to PATH, or set NZ_CLANG / NZ_TOOLCHAIN.\n"
                         "       The LLVM IR was written to " << irFile.string() << "\n";
            return 1;
        }
        if (tc.bundled) std::cout << "[nzc] Using bundled toolchain (no external install needed)\n";

        fs::path runtimeSrc = findRuntime(binDir);
        if (runtimeSrc.empty()) {
            std::cerr << "Error: runtime/nz_runtime.c not found (looked next to nzc and in ./runtime).\n"
                         "       Set NZ_RUNTIME=<path to nz_runtime.c>.\n";
            return 1;
        }

        std::cout << "[nzc] Compiling runtime...\n";
        if (runCmd(clang + targetFlag + " -O2 -c " + quote(runtimeSrc) + " -o " + quote(rtObj)) != 0) {
            std::cerr << "Failed to compile runtime\n";
            return 1;
        }

        std::cout << "[nzc] Compiling IR to object...\n";
        if (runCmd(clang + targetFlag + " -O2 -Wno-override-module -c " + quote(irFile) + " -o " + quote(objFile)) != 0) {
            std::cerr << "Failed to compile IR\n";
            return 1;
        }

        std::cout << "[nzc] Linking executable " << exePath.string() << "...\n";
        if (runCmd(clang + targetFlag + " " + quote(objFile) + " " + quote(rtObj) + " -o " + quote(exePath) + (winTarget ? "" : " -pthread")) != 0) {
            std::cerr << "Link failed\n";
            return 1;
        }

        std::error_code ec;
        fs::remove(rtObj, ec);
        if (!emitObj) fs::remove(objFile, ec);
        else std::cout << "[nzc] Kept " << objFile.string() << "\n";

        std::cout << "[nzc] Success -> " << exePath.string() << "\n";

        if (runAfter && winTarget != kWindows) {
            std::cout << "[nzc] Cross-compiled: not running on this host.\n";
        } else if (runAfter) {
            std::cout << "[nzc] Running...\n";
            fs::path abs = fs::absolute(exePath, ec);
            int status = runCmd(quote(abs));
#ifndef _WIN32
            // std::system returns a wait status: exit(1) would otherwise become 0
            status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
#endif
            return status;
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
}
