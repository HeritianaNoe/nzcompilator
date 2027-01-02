/**
 * nzc - .nz compiler driver (Linux / macOS / Windows)
 *
 * Usage:
 *   nzc --version
 *   nzc --help
 *   nzc create <name>             New project: <name>/build.json, src/main.nz, build/
 *   nzc run   [dir | main.nz]     Compile and run
 *   nzc build [dir | main.nz]     Compile; a project (build.json) writes into its build directory
 *   nzc clear [dir]               Empty the project's build directory
 *
 * Pipeline: .nz -> LLVM IR (.ll) -> clang -> native executable (.exe on Windows)
 * Requires `clang` (LLVM 18) on PATH, or the NZ_CLANG environment variable.
 *
 * Version: 0.1.4.937
 */
#define NZC_VERSION "0.1.4.937"
#include "Lexer.hpp"
#include "Parser.hpp"
#ifdef NZ_USE_ANTLR_FRONTEND
#include "ANTLRFrontend.hpp"
#endif
#include "SemanticAnalyzer.hpp"
#include "Diagnostics.hpp"
#include "PackageName.hpp"
#include "Qualify.hpp"
#include "Project.hpp"
#ifndef NZC_CHECK_ONLY            // NZC_CHECK_ONLY: front-end only build (no LLVM), used by the test-suite
#include "Codegen.hpp"
#include "llvm/ADT/SmallString.h"
#include "llvm/Support/FileSystem.h"
#ifdef _WIN32
#include "llvm/Support/Program.h"
#include <optional>
#endif
#endif

#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <cstdlib>
#include <filesystem>
#include <chrono>
#include <system_error>
#include <algorithm>
#include <map>
#include <set>
#ifndef _WIN32
#include <sys/wait.h>
#include <fcntl.h>
#include <spawn.h>
#include <unistd.h>
#include <cerrno>
extern char** environ;
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>          // _NSGetExecutablePath (no /proc on macOS)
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
//   * the program is the list of top-level statements of the entry file (main.nz): there is no main();
//     imported files may only contain declarations (import, class, interface, struct, function, variable)
// ---------------------------------------------------------------------------
struct UnitLoader {
    std::set<std::string> done;
    std::vector<std::string> stack;
    std::map<std::string, std::string> declaredIn;   // top-level name -> file
    std::vector<DeclPtr> decls;
    Qualifier qualifier;                             // same type name in several packages
    fs::path installDir;                             // where nzc lives: fallback for lib/*.nz
    const nzproj::Project* project = nullptr;        // build.json: package -> files

    bool loadPackage(const std::vector<fs::path>& files, const std::string& packageName,
                     const fs::path& entryFile) {
        // all files of one package see each other's types, whatever the loading order
        for (const auto& f : files) {
            std::error_code ec;
            if (!fs::is_regular_file(f, ec)) continue;
            for (const auto& type : Qualifier::localTypes(Qualifier::words(readFile(f.string()))))
                qualifier.declare(type, packageName);
        }
        for (const auto& f : files) {
            std::error_code ec;
            if (fs::equivalent(f, entryFile, ec)) continue;
            if (!fs::is_regular_file(f, ec)) {
                std::cerr << "[nzc] error: build.json: file not found: " << f.string() << "\n";
                return false;
            }
            if (!load(f, false, true, packageName)) return false;
        }
        return true;
    }

    // Key used in declaredIn: plain name for types/vars; name + param types for functions
    // so true overloads (different signatures) are allowed at the top level.
    static std::string typeKey(const Type& t) {
        switch (t.kind) {
            case TypeKind::Int: return "int";
            case TypeKind::Bool: return "bool";
            case TypeKind::Double: return "double";
            case TypeKind::String: return "string";
            case TypeKind::Void: return "void";
            case TypeKind::Array:
                return (t.element ? typeKey(*t.element) : "?") + "[]";
            case TypeKind::Class: case TypeKind::Struct: case TypeKind::Interface:
            case TypeKind::Enum: case TypeKind::TypeParam: case TypeKind::Generic: {
                std::string s = t.name.empty() ? "obj" : t.name;
                for (const auto& a : t.typeArgs) s += "<" + typeKey(a) + ">";
                return s;
            }
            default: return "?";
        }
    }

    static const char* declName(Decl* d, std::string& out) {
        switch (d->kind) {
            case DeclKind::Class:     out = static_cast<ClassDecl*>(d)->name; return "class";
            case DeclKind::Struct:    out = static_cast<StructDecl*>(d)->name; return "struct";
            case DeclKind::Interface: out = static_cast<InterfaceDecl*>(d)->name; return "interface";
            case DeclKind::Function: {
                auto* fn = static_cast<FunctionDecl*>(d);
                out = fn->name;
                for (const auto& p : fn->params) out += "#" + typeKey(p.type);
                if (fn->params.empty()) out += "#";
                return "function";
            }
            case DeclKind::Global:    out = static_cast<GlobalDecl*>(d)->var->name; return "variable";
            default: return nullptr;
        }
    }

    bool systemImported = false;                     // `import nz.system;` seen: Thread / Lock / Future allowed
    bool usesDateTime = false;                       // auto-import lib/nz/system/datetime.nz

    bool loadDateTime() {
        if (!usesDateTime) return true;
        for (const char* n : {"Date", "Time", "DateTime"})
            if (declaredIn.count(n)) return true;    // user-defined types win
        std::error_code ec;
        for (const auto& root : {installDir, installDir / "..", installDir / ".." / ".."})
            if (fs::exists(root / "lib" / "nz" / "system" / "datetime.nz", ec))
                return load(root / "lib" / "nz" / "system" / "datetime.nz", false, true);
        std::cerr << Diagnostics::plain("", "lib/nz/system/datetime.nz not found next to nzc") << "\n";
        return false;
    }

    bool load(const fs::path& file, bool entry, bool imported, const std::string& expectedPackage = "") {
        std::error_code ec;
        const std::string key = fs::weakly_canonical(file, ec).string();

        if (std::find(stack.begin(), stack.end(), key) != stack.end()) {
            std::string cycle = "circular import: ";
            for (auto& f : stack) cycle += fs::path(f).filename().string() + " -> ";
            std::cerr << Diagnostics::plain("", cycle + file.filename().string()) << "\n";
            return false;
        }
        if (done.count(key)) return true;   // already loaded (diamond import)

        std::cout << "[nzc] " << (imported ? "Importing " : "Parsing ") << file.string() << "...\n";
        stack.push_back(key);

        std::string source = readFile(file.string());
        const int fileId = Diagnostics::registerFile(file.string(), source);
        if (file.filename() != "system.nz") {
            Lexer scan(source);
            for (Token t = scan.nextToken(); t.type != TokenType::Eof && t.type != TokenType::Error; t = scan.nextToken())
                if (t.type == TokenType::Ident && (t.lexeme == "Date" || t.lexeme == "Time" || t.lexeme == "DateTime"))
                    usesDateTime = true;
        }
        // Package of this file, as declared (mandatory, checked after parsing).
        std::string ownPackage;
        {
            const auto w = Qualifier::words(source);
            for (size_t i = 0; i + 1 < w.size(); ++i)
                if (w[i].text == "package") {
                    ownPackage = w[i + 1].text;
                    for (size_t k = i + 2; k + 1 < w.size() && w[k].text == "."; k += 2) ownPackage += "." + w[k + 1].text;
                    break;
                }
        }
        int syntaxErrors = 0;
        auto parse = [&](const std::string& text) {
        std::unique_ptr<CompilationUnit> unit;
        try {
#ifdef NZ_USE_ANTLR_FRONTEND
            // ANTLR shadow parse + legacy AST compatibility bridge.
            // The bridge preserves existing AST, semantic analysis and LLVM behavior.
            ANTLRFrontend frontend;
            unit = frontend.parse(text, file.string(), fileId);
            syntaxErrors = unit ? 0 : 1;
#else
            Lexer lexer(text, fileId);
            Parser parser(lexer);
            unit = parser.parseCompilationUnit(file.string());
            syntaxErrors = parser.errorCount();
#endif
        } catch (const ParseError& e) {      // lexical error on the very first token
            std::cerr << Diagnostics::format(e.token, "error", e.message) << "\n";
            syntaxErrors = 1;
        }
        return unit;
        };
        const std::string parsedText = Qualifier::placeholders(source, ownPackage);
        std::unique_ptr<CompilationUnit> unit = parse(parsedText);
        if (!unit) {
            if (!Diagnostics::json())
                std::cerr << file.string() << ": " << syntaxErrors << " syntax error" << (syntaxErrors == 1 ? "" : "s")
                          << " - compilation stopped\n";
            return false;
        }

        for (const auto& d : unit->declarations) {
            std::string packageName;
            if (d->kind == DeclKind::Package)
                packageName = static_cast<const PackageDecl*>(d.get())->name;
            else if (d->kind == DeclKind::Import) {
                const auto* imp = static_cast<const ImportDecl*>(d.get());
                if (!imp->isPackageStyle) continue;
                packageName = imp->path;
            } else {
                continue;
            }
            if (!isValidPackageName(packageName)) {
                std::cerr << Diagnostics::format(d->location, "error",
                             "Package names must contain only lowercase letters a-z, separated by dots",
                             int(packageName.size())) << "\n";
                return false;
            }
        }

        // Every source file declares exactly one package.
        {
            const PackageDecl* declaredPackage = nullptr;
            bool duplicatePackage = false;
            for (const auto& d : unit->declarations) {
                if (d->kind == DeclKind::Package) {
                    if (declaredPackage) duplicatePackage = true;
                    declaredPackage = static_cast<const PackageDecl*>(d.get());
                }
            }
            if (!declaredPackage) {
                // suggest a name made from the directory (package names: a-z and dots only)
                std::string suggestion;
                for (char c : expectedPackage.empty() ? fs::path(key).parent_path().filename().string() : expectedPackage)
                    if ((c >= 'a' && c <= 'z') || c == '.') suggestion += c;
                if (!isValidPackageName(suggestion)) suggestion = "app";
                std::cerr << Diagnostics::plain(file.string(),
                             "missing package declaration: add 'package " + suggestion + ";' at the top of the file") << "\n";
                return false;
            }
            const std::string& actual = declaredPackage->name;
            if (duplicatePackage || (!expectedPackage.empty() && actual != expectedPackage)) {
                const std::string message = duplicatePackage
                    ? "a source file may declare only one package"
                    : "package \"" + actual + "\" does not match expected package \"" +
                      expectedPackage + "\" for this directory";
                std::cerr << Diagnostics::format(declaredPackage->location, "error", message,
                                                 int(actual.size())) << "\n";
                return false;
            }
        }

        // 1. imports first (depth-first), so their declarations come before ours
        for (auto& d : unit->declarations) {
            if (d->kind != DeclKind::Import) continue;
            auto* imp = static_cast<ImportDecl*>(d.get());
            if (imp->isPackageStyle ? imp->path == "nz.system" : fs::path(imp->path).stem() == "system")
                systemImported = true;
            if (project && imp->isPackageStyle) {
                const auto own = project->packages.find(imp->path);
                if (own != project->packages.end()) {
                    if (!loadPackage(own->second, imp->path, project->rootDir() / "main.nz")) return false;
                    continue;
                }
            }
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
                    std::string why = "cannot find package \"" + imp->path + "\" (looked for lib/" + pkg + ".nz)";
                    if (imp->path == "nz.datetime")
                        why = "package \"nz.datetime\" was renamed \"nz.system\": write 'import nz.system;'";
                    if (imp->path == "nz.encoding")
                        why = "package \"nz.encoding\" was renamed \"nz.system.encoding\": write 'import nz.system.encoding;'";
                    if (imp->path == "nz.map")
                        why = "package \"nz.map\" was renamed \"nz.collections.map\": write 'import nz.collections.map;'";
                    std::cerr << Diagnostics::format(imp->location, "error", why, int(imp->path.size())) << "\n";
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
                std::cerr << Diagnostics::format(imp->location, "error",
                             "cannot find imported file \"" + imp->path + "\" (looked for " + target.string() + ")",
                             int(imp->path.size()) + 2) << "\n";
                return false;
            }
            if (!load(target, false, true, imp->isPackageStyle ? imp->path : "")) return false;
        }

        // 2. types with the same name in several packages: rewrite this file to unique names
        for (const auto& type : Qualifier::localTypes(Qualifier::words(source))) qualifier.declare(type, ownPackage);
        std::string resolved;
        if (!qualifier.resolve(source, ownPackage, fileId, resolved)) {
            Diagnostics::errorReported();
            return false;
        }
        if (resolved != parsedText) {
            unit = parse(resolved);
            if (!unit) return false;
        }

        // 3. this file's own declarations
        for (auto& d : unit->declarations) {
            if (d->kind == DeclKind::Import || d->kind == DeclKind::Package) continue;
            std::string name;
            const char* what = declName(d.get(), name);
            if (what) {
                if ((name == "main" || name.compare(0, 5, "main#") == 0) && !entry) {
                    // "main" is the entry function the parser builds from the top-level statements
                    std::cerr << Diagnostics::format(d->location, "error",
                                 "statements are only allowed at the top level of the entry file main.nz, "
                                 "not in an imported file (put them in a function)") << "\n";
                    return false;
                }
                auto prev = declaredIn.find(name);
                if (prev != declaredIn.end()) {
                    std::cerr << Diagnostics::format(d->location, "error",
                                 std::string(what) + " '" + name + "' is already defined in " + prev->second) << "\n";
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
    std::cerr << "Usage:\n"
              << "  " << argv0 << " --version\n"
              << "  " << argv0 << " --help\n"
              << "  " << argv0 << " create <name>                  New project in <name>/\n"
              << "  " << argv0 << " run   [dir | main.nz] [options]  Compile and run\n"
              << "  " << argv0 << " build [dir | main.nz] [options]  Compile to a native binary\n"
              << "  " << argv0 << " clear [dir]                    Empty the build directory of a project\n"
              << "\n"
              << "Options:\n"
              << "  -o <file>     Output name (default: <build>/<project> in a project, else a.out / a.exe)\n"
              << "  --emit-ir     Write LLVM IR to <n>.ll\n"
              << "  --emit-obj    Keep object file <n>.o\n"
              << "  --target <t>  Target triple, e.g. x86_64-w64-windows-gnu (cross-compile)\n"
              << "  --link <file> Link an additional native object or library into the NZ executable\n"
              << "  test [dir]    Compile and run every *_test.nz file\n"
              << "  -run          Compile and run immediately (legacy; prefer: nzc run ...)\n"
              << "  --check       Only check the program (syntax + semantic), do not build\n"
              << "  --max-errors=N      Stop after N errors (default 1, 0 = no limit)\n"
              << "  --diagnostics=json  One JSON diagnostic per line on stderr\n"
              << "  --version     Print version (" NZC_VERSION ") and exit\n"
              << "  -h, --help    Show this help\n"
              << "\n"
              << "Environment: NZ_TOOLCHAIN=<dir>  NZ_CLANG=<clang>  NZ_RUNTIME=<nz_runtime.c>  NZ_TARGET=<triple>\n"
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
#elif defined(__APPLE__)
    {
        char buf[4096];
        uint32_t size = sizeof(buf);
        if (_NSGetExecutablePath(buf, &size) == 0) {
            fs::path p = fs::weakly_canonical(fs::path(buf), ec);
            if (!ec) return p.parent_path();
        }
    }
#else
    fs::path p = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) return p.parent_path();
#endif
    return fs::absolute(argv0, ec).parent_path();
}

// External programs are started with an argument vector, never through a shell:
// file names containing $( ) ` ; & | or quotes stay plain text.
static std::string arg(const fs::path& p) { return p.u8string(); }

// Returns the exit code, 128 + N if killed by signal N, 127 if it could not be started.
static int runCmd(const std::vector<std::string>& args, bool quiet = false) {
    if (args.empty() || args[0].empty()) return 127;
    std::cout.flush();
#if defined(_WIN32) && defined(NZC_CHECK_ONLY)
    (void)quiet; return 127;                  // front-end only build: nothing to start
#elif defined(_WIN32)
    std::string program = args[0];
    if (!fs::exists(fs::u8path(program))) {
        auto found = llvm::sys::findProgramByName(program);
        if (!found) return 127;
        program = *found;
    }
    std::vector<llvm::StringRef> argv(args.begin(), args.end());
    std::optional<llvm::StringRef> redirects[] = {std::nullopt, llvm::StringRef(""), llvm::StringRef("")};
    const int rc = llvm::sys::ExecuteAndWait(program, argv, std::nullopt,
        quiet ? llvm::ArrayRef<std::optional<llvm::StringRef>>(redirects)
              : llvm::ArrayRef<std::optional<llvm::StringRef>>());
    return rc < 0 ? 127 : rc;
#else
    std::vector<char*> argv;
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    if (quiet) {
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    }
    pid_t pid = 0;
    const int err = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    if (err != 0) return 127;
    int status = 0;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) return 127;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 128;
#endif
}

/* "nzc test [dir | file]": every *_test.nz is a program; exit code 0 means it passed. */
static int runTests(const std::string& self, const fs::path& where) {
    std::error_code ec;
    std::vector<fs::path> files;
    auto isTest = [](const fs::path& p) {
        const std::string n = p.filename().u8string();
        return n.size() > 8 && n.compare(n.size() - 8, 8, "_test.nz") == 0;
    };
    if (fs::is_regular_file(where, ec)) {
        files.push_back(where);
    } else {
        for (fs::recursive_directory_iterator it(where, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            const std::string name = it->path().filename().u8string();
            if (it->is_directory(ec) && (name == "build" || (!name.empty() && name[0] == '.')))
                it.disable_recursion_pending();
            else if (isTest(it->path()))
                files.push_back(it->path());
        }
    }
    if (files.empty()) {
        std::cerr << "[nzc] error: no *_test.nz file under " << where.u8string() << "\n";
        return 1;
    }
    std::sort(files.begin(), files.end());

    const fs::path out = fs::temp_directory_path() /
        ("nzc-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(out);
    const fs::path start = fs::current_path();
    int passed = 0, failed = 0;
    for (size_t i = 0; i < files.size(); ++i) {
        const fs::path file = fs::absolute(files[i]);
        const fs::path program = out / ("t" + std::to_string(i) + (kWindows ? ".exe" : ""));
        fs::current_path(file.parent_path());          // tests open their data by relative path
        const bool built = runCmd({self, "build", arg(file), "-o", arg(program)}, true) == 0;
        if (!built) runCmd({self, "build", arg(file), "-o", arg(program)});   // again, to show why
        const bool ok = built && runCmd({arg(program)}) == 0;
        fs::current_path(start);
        std::cout << (ok ? "PASS " : "FAIL ") << files[i].u8string() << (built ? "" : " (does not compile)") << "\n";
        ok ? ++passed : ++failed;
    }
    fs::remove_all(out, ec);
    std::cout << "\n" << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}

static bool commandWorks(const std::string& exe) {
    return runCmd({exe, "--version"}, true) == 0;
}

// Locate the clang executable used for the last stages (IR -> object -> exe).
static std::string findClang(const fs::path& binDir) {
    if (const char* env = std::getenv("NZ_CLANG")) return env;
    std::vector<std::string> candidates;
    std::error_code ec;
    for (const char* name : {"clang.exe", "clang"})
        if (fs::exists(binDir / name, ec)) candidates.push_back(arg(binDir / name));
    if (kWindows) {
        candidates.push_back("clang");
        candidates.push_back("C:\\Program Files\\LLVM\\bin\\clang.exe");
    } else {
        candidates.push_back("clang-18");
        candidates.push_back("clang");
    }
    for (auto& c : candidates)
        if (commandWorks(c)) return c;
    return "";
}


struct Toolchain {
    std::string clang;   // program path or name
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
        tc.clang = env;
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
                tc.clang = arg(bundled);
                tc.bundled = true;
                if (tc.triple.empty()) tc.triple = "x86_64-w64-windows-gnu";
                return tc;
            }
        }
    }
    tc.clang = findClang(binDir);
    return tc;
}

// Prebuilt runtime (package layout first, then the CMake build tree). Empty: compile nz_runtime.c instead,
// which also happens when NZ_RUNTIME names a source file or when cross-compiling with --target.
static fs::path findRuntimeLib(const fs::path& binDir) {
    if (std::getenv("NZ_RUNTIME") || std::getenv("NZ_NO_GC")) return {};
    std::error_code ec;
    for (const auto& p : {binDir / ".." / "libs" / "release" / "static" / "libnz_runtime.a",
                          binDir / "libs" / "release" / "static" / "libnz_runtime.a"}) {
        if (fs::exists(p, ec)) return p;
    }
    return {};
}

// Private directory for intermediate files, removed on every exit path.
#ifndef NZC_CHECK_ONLY
struct TempDir {
    fs::path path;
    bool create() {
        llvm::SmallString<256> out;
        if (llvm::sys::fs::createUniqueDirectory("nzc", out)) return false;
        path = std::string(out.str());
        return true;
    }
    ~TempDir() {
        std::error_code ec;
        if (!path.empty()) fs::remove_all(path, ec);
    }
};
#endif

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
    Diagnostics::maxErrors() = 1;   // --max-errors overrides
    std::string inputPath;
    std::string outputName;
    std::string targetTriple;
    if (const char* t = std::getenv("NZ_TARGET")) targetTriple = t;
    std::vector<std::string> nativeLinkInputs;
    bool emitObj = false;
    bool emitIr = false;
    bool runAfter = false;
    bool checkOnly = false;
    std::string command;          // "run", "build" or "clear"

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            usage(argv[0]);
            return 0;
        } else if (arg == "--version" || arg == "-v") {
            std::cout << "nzc " << NZC_VERSION << "\n";
            return 0;
        } else if (arg == "create") {
            if (i + 2 != argc) {
                std::cerr << "[nzc] error: usage: nzc create <name>\n";
                return 1;
            }
            try {
                const std::string name = argv[++i];
                std::cout << "[nzc] Creating project '" << name << "'\n";
                nzproj::create(name);
                std::cout << "\nNext:\n  nzc run " << name << "\n";
                return 0;
            } catch (const std::exception& e) {
                std::cerr << "[nzc] error: " << e.what() << "\n";
                return 1;
            }
        } else if (command.empty() && inputPath.empty() && (arg == "run" || arg == "build" || arg == "clear" || arg == "test")) {
            command = arg;
            if (arg == "run") runAfter = true;
        } else if (arg == "-o" && i + 1 < argc) {
            outputName = argv[++i];
        } else if (arg == "--target" && i + 1 < argc) {
            targetTriple = argv[++i];
        } else if (arg == "--link" && i + 1 < argc) {
            nativeLinkInputs.emplace_back(argv[++i]);
        } else if (arg == "--emit-ir") {
            emitIr = true;
        } else if (arg == "--emit-obj") {
            emitObj = true;
        } else if (arg == "-run") {
            runAfter = true;
        } else if (arg.rfind("--max-errors=", 0) == 0) {
            const std::string n = arg.substr(13);
            if (n.empty() || n.size() > 6 || n.find_first_not_of("0123456789") != std::string::npos) {
                std::cerr << "[nzc] error: --max-errors expects a number (0 = no limit)\n";
                return 1;
            }
            Diagnostics::maxErrors() = std::stoi(n);
        } else if (arg == "--diagnostics=json") {
            Diagnostics::json() = true;
        } else if (arg == "--check") {
            checkOnly = true;
        } else if (!arg.empty() && arg[0] != '-') {
            inputPath = arg;
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            usage(argv[0]);
            return 1;
        }
    }

    // nzc <file> without a command is rejected (--check builds nothing, so it stays allowed)
    if (command.empty() && !checkOnly) {
        if (argc < 2) usage(argv[0]);
        else std::cerr << "[nzc] error: missing command. Use: nzc build " << (inputPath.empty() ? "<dir | main.nz>" : inputPath)
                       << (outputName.empty() ? "" : " -o " + outputName) << "   (or nzc run)\n";
        return 1;
    }

    if (command == "test") {
#ifdef _WIN32
        const fs::path self = exeDir(argv[0]) / "nzc.exe";
#else
        const fs::path self = exeDir(argv[0]) / "nzc";
#endif
        try {
            return runTests(arg(self), inputPath.empty() ? fs::path(".") : fs::u8path(inputPath));
        } catch (const std::exception& e) {
            std::cerr << "[nzc] error: " << e.what() << "\n";
            return 1;
        }
    }

    // A directory with build.json is a project; any other input keeps the main.nz rule.
    //   nzc build          -> ./
    //   nzc build <dir>    -> <dir>/build.json, else <dir>/main.nz
    nzproj::Project project;
    bool inProject = false;
    {
        std::error_code ec;
        const fs::path where = inputPath.empty() ? fs::path(".") : fs::path(inputPath);
        const bool isDir = fs::is_directory(where, ec);
        inProject = isDir && fs::exists(where / "build.json", ec);
        try {
            if (inProject) project = nzproj::load(where);
            if (command == "clear") {
                if (!inProject) {
                    std::cerr << "[nzc] error: no build.json in " << where.string() << "\n";
                    return 1;
                }
                const size_t n = nzproj::clear(project);
                std::cout << "[nzc] Cleared " << project.buildDir().string() << " (" << n << " item"
                          << (n == 1 ? "" : "s") << ")\n";
                return 0;
            }
        } catch (const std::exception& e) {
            std::cerr << "[nzc] error: " << e.what() << "\n";
            return 1;
        }
        if (inProject) inputPath = (project.rootDir() / "main.nz").string();
        else if (inputPath.empty()) inputPath = "main.nz";
        else if (isDir) inputPath = (where / "main.nz").string();
        if (!fs::exists(inputPath, ec)) {
            std::cerr << "[nzc] error: entry file not found: " << inputPath
                      << " (a .nz program starts from main.nz)\n";
            return 1;
        }
        const std::string entry = fs::path(inputPath).filename().u8string();
        const bool isTestFile = entry.size() > 8 && entry.compare(entry.size() - 8, 8, "_test.nz") == 0;
        if (entry != "main.nz" && !isTestFile) {
            if (!Diagnostics::json()) std::cerr << "[nzc] warning: the entry file of a .nz program should be named main.nz ("
                      << inputPath << ")\n";
        }
    }

    // Resolve the toolchain first: it decides the target (and so the .exe suffix).
    fs::path binDir = exeDir(argv[0]);
    Toolchain tc = findToolchain(binDir, targetTriple);
    const bool winTarget = tc.triple.empty() ? kWindows : isWindowsTriple(tc.triple);
    const bool gnuWindowsTarget = winTarget &&
        (tc.bundled || tc.triple.find("gnu") != std::string::npos ||
         tc.triple.find("mingw") != std::string::npos);

    if (outputName.empty() && inProject && !checkOnly) {
        std::error_code ec;
        fs::create_directories(project.buildDir(), ec);
        if (ec) {
            std::cerr << "[nzc] error: cannot create " << project.buildDir().string() << ": " << ec.message() << "\n";
            return 1;
        }
        outputName = (project.buildDir() / fs::u8path(project.name)).u8string();
        // add .exe here: a dot in the project name is not an extension
        if (winTarget) outputName += ".exe";
    }
    if (outputName.empty()) outputName = winTarget ? "a.exe" : "a.out";
    fs::path exePath(outputName);
    if (winTarget && exePath.extension() != ".exe") exePath += ".exe";
    // "-o out/pong/pong.exe": create the output folder (the linker does not).
    if (!checkOnly && exePath.has_parent_path()) {
        std::error_code dirEc;
        fs::create_directories(exePath.parent_path(), dirEc);   // a failure is reported by the linker
    }

#ifdef NZ_ENABLE_NZNATIVE
    fs::path nzNativeLibrary;
    fs::path nzNativeLinkLibrary;
    {
        std::vector<fs::path> candidates;
#  if defined(_WIN32)
        const char* libraryName = "nz_native.dll";
#  elif defined(__APPLE__)
        const char* libraryName = "libnz_native.dylib";
#  else
        const char* libraryName = "libnz_native.so";
#  endif
#  ifdef NZ_NZNATIVE_LIBRARY_DIR
        candidates.emplace_back(fs::u8path(NZ_NZNATIVE_LIBRARY_DIR) / libraryName);
#  endif
        candidates.emplace_back(binDir / libraryName);
        candidates.emplace_back(binDir / "nznative" / libraryName);
        if (winTarget != kWindows) candidates.clear();   // cross-compiling: the host library cannot be linked
        std::error_code libraryEc;
        for (const auto& candidate : candidates) {
            if (fs::is_regular_file(candidate, libraryEc)) {
                nzNativeLibrary = fs::weakly_canonical(candidate, libraryEc);
                break;
            }
        }
        if (nzNativeLibrary.empty()) {
            std::cerr << "[nzc] Warning: NZNative shared library was not found; GUI runtime will not be deployed.\n";
        } else {
#  if defined(_WIN32)
            // The linker consumes the import library; the DLL itself is copied beside the app below.
            fs::path importCandidate = nzNativeLibrary.parent_path() / "nz_native.lib";
            if (fs::is_regular_file(importCandidate, libraryEc)) nzNativeLinkLibrary = importCandidate;
#  else
            nzNativeLinkLibrary = nzNativeLibrary;
#  endif
        }
    }
#endif

    // Base name for intermediate files (strip a known extension only)
    fs::path basePath(outputName);
    {
        std::string ext = basePath.extension().string();
        if (ext == ".exe" || ext == ".o" || ext == ".obj" || ext == ".ll")
            basePath.replace_extension("");
    }
    // clang <--target=...> <args...>
    auto clangCmd = [&](std::initializer_list<std::string> rest) {
        std::vector<std::string> cmd{tc.clang};
        if (!tc.triple.empty()) cmd.push_back("--target=" + tc.triple);
        cmd.insert(cmd.end(), rest);
        return cmd;
    };

    Diagnostics::immediate() = true;
    try {
        UnitLoader loader;
        loader.installDir = binDir;
        if (inProject) {
            // files of the default package are visible to main.nz without an import
            loader.project = &project;
            const auto own = project.packages.find(project.defaultPackage);
            if (own != project.packages.end() &&
                !loader.loadPackage(own->second, project.defaultPackage, inputPath)) return 1;
        }
        if (!loader.load(inputPath, true, false, inProject ? project.defaultPackage : "") ||
            !loader.loadDateTime()) return 1;
        auto unit = std::make_unique<CompilationUnit>();
        unit->filename = inputPath;
        unit->declarations = std::move(loader.decls);
        unit->systemImported = loader.systemImported;

        std::cout << "[nzc] Semantic analysis...\n";
        SemanticAnalyzer sema;
        const bool semaOk = sema.analyze(*unit);
        // warnings never stop the build; they are printed first, then the errors
        auto inStdLib = [&](const Token& t) {
            std::error_code ec;
            const fs::path f = fs::weakly_canonical(Diagnostics::fileName(t.file), ec);
            for (const auto& root : {binDir, binDir / "..", binDir / ".." / ".."}) {
                const std::string lib = fs::weakly_canonical(root / "lib", ec).string();
                if (!lib.empty() && f.string().compare(0, lib.size(), lib) == 0) return true;
            }
            return false;
        };
        std::vector<SemanticError> shownWarnings;
        for (const auto& w : sema.warnings())
            if (!inStdLib(w.location)) shownWarnings.push_back(w);
        auto byPos = [](const SemanticError& a, const SemanticError& b) {
            if (a.location.file != b.location.file) return a.location.file < b.location.file;
            if (a.location.line != b.location.line) return a.location.line < b.location.line;
            return a.location.column < b.location.column;
        };
        std::stable_sort(shownWarnings.begin(), shownWarnings.end(), byPos);
        for (const auto& w : shownWarnings) std::cerr << w.format("warning") << "\n";
        int semaErrors = 0;
        if (!semaOk) {
            std::vector<SemanticError> sorted = sema.errors();
            std::stable_sort(sorted.begin(), sorted.end(), byPos);
            for (const auto& e : sorted) {
                if (e.message.find("[note]") != std::string::npos) continue;
                ++semaErrors;   // already printed by the analyzer as it was found
            }
        }
                // Free-function keys are "name#type#type"; the synthetic entry is still "main" or "main#..."
        bool hasMain = false;
        for (const auto& kv : loader.declaredIn) {
            if (kv.first == "main" || kv.first.compare(0, 5, "main#") == 0) { hasMain = true; break; }
        }
        if (!hasMain) {
            std::cerr << Diagnostics::plain(inputPath, "nothing to run: a .nz program is the list of statements "
                         "written at the top level of main.nz (there is no main()), e.g.  write(\"Hello\");") << "\n";
            ++semaErrors;
        }
        if (semaErrors > 0) {
            if (Diagnostics::json()) return 1;
            std::cerr << semaErrors << " error" << (semaErrors == 1 ? "" : "s");
            if (!shownWarnings.empty()) std::cerr << " and " << shownWarnings.size() << " warning" << (shownWarnings.size() == 1 ? "" : "s");
            std::cerr << " - compilation stopped\n";
            return 1;
        }
        {
            if (!shownWarnings.empty())
                std::cout << "[nzc] " << shownWarnings.size() << " warning" << (shownWarnings.size() == 1 ? "" : "s") << "\n";
        }
        if (checkOnly) {
            std::cout << "[nzc] Check OK: no errors in " << inputPath << "\n";
            return 0;
        }
#ifdef NZC_CHECK_ONLY
        std::cout << "[nzc] Check OK (front-end only build)\n";
        return 0;
#else

        std::cout << "[nzc] Generating LLVM IR...\n";
        Codegen cg("nz_module");
        if (!tc.triple.empty()) cg.setTargetTriple(tc.triple);
        if (!cg.generate(*unit)) {
            std::cerr << "Code generation failed\n";
            return 1;
        }

        TempDir tmp;
        if (!tmp.create()) {
            std::cerr << "Error: cannot create a temporary directory\n";
            return 1;
        }
        // Intermediates go to the temp directory unless the user asked to keep them (or cannot link).
        const bool keepIr = emitIr || tc.clang.empty();
        fs::path irFile = keepIr ? basePath : tmp.path / "program";
        irFile += ".ll";
        fs::path objFile = emitObj ? basePath : tmp.path / "program";
        objFile += ".o";

        cg.emitIR(irFile.string());
        if (keepIr) std::cout << "[nzc] Wrote " << irFile.string() << "\n";

        if (tc.clang.empty()) {
            std::cerr << "Error: no clang/lld found. Unzip nzc-toolchain-windows-x64.zip next to nzc.exe (creates .\\toolchain),\n"
                         "       or install clang and add it to PATH, or set NZ_CLANG / NZ_TOOLCHAIN.\n"
                         "       The LLVM IR was written to " << irFile.string() << "\n";
            return 1;
        }
        if (tc.bundled) std::cout << "[nzc] Using bundled toolchain (no external install needed)\n";

        std::string extraObjects;
        // NZStd (runtime + standard natives) next to nzc: programs link to it dynamically.
        // NZ_STATIC, NZ_RUNTIME, NZ_NO_GC and --target keep the self-contained executable.
        fs::path stdShared, stdLink;
        if (targetTriple.empty() && !std::getenv("NZ_STATIC") && !std::getenv("NZ_RUNTIME") && !std::getenv("NZ_NO_GC")) {
            std::error_code sec;
            const fs::path lib = binDir / (kWindows ? "nz_libstd.dll" :
#if defined(__APPLE__)
                                           "libnz_libstd.dylib");
#else
                                           "libnz_libstd.so");
#endif
            const fs::path imp = kWindows ? binDir / "libnz_libstd.dll.a" : lib;
            if (fs::is_regular_file(lib, sec) && fs::is_regular_file(imp, sec)) { stdShared = lib; stdLink = imp; }
        }
        fs::path runtime = !stdShared.empty() ? stdLink
                         : targetTriple.empty() ? findRuntimeLib(binDir) : fs::path();
        if (runtime.empty()) {
            const fs::path runtimeSrc = findRuntime(binDir);
            if (runtimeSrc.empty()) {
                std::cerr << "Error: runtime/nz_runtime.c not found (looked next to nzc and in ./runtime).\n"
                             "       Set NZ_RUNTIME=<path to nz_runtime.c>.\n";
                return 1;
            }
            runtime = tmp.path / "nz_runtime.o";
            std::cout << "[nzc] Compiling runtime...\n";
            // The collector sources sit next to the runtime: <root>/runtime and <root>/third_party/bdwgc
            const fs::path gc = runtimeSrc.parent_path() / ".." / "third_party" / "bdwgc";
            const std::string gcInclude = "-I" + arg(gc / "include");
            auto compileGc = [&](const fs::path& src, const fs::path& out, bool silent) {
                std::vector<std::string> cmd = clangCmd({"-O2", "-DNZ_GC", "-DLARGE_CONFIG", "-DGC_THREADS", "-DGC_BUILTIN_ATOMIC",
                    "-DGC_NOT_DLL", "-DDONT_USE_USER32_DLL", "-D_GNU_SOURCE", gcInclude, "-c", arg(src), "-o", arg(out)});
                if (silent) cmd.push_back("-w");
                return runCmd(cmd);
            };
            const fs::path gcObj = tmp.path / "gc.o";
            const bool noGc = std::getenv("NZ_NO_GC") != nullptr;   // for ASan / Valgrind runs of NZ programs
            if (noGc ? runCmd(clangCmd({"-O2", "-c", arg(runtimeSrc), "-o", arg(runtime)})) != 0
                     : compileGc(runtimeSrc, runtime, false) != 0 ||
                       compileGc(gc / "extra" / "gc.c", gcObj, true) != 0) {
                std::cerr << "Failed to compile runtime\n";
                return 1;
            }
            if (!noGc) extraObjects = arg(gcObj);
        }

#ifdef NZ_ENABLE_NZNATIVE
        fs::path nzLoaderObject;
        if (!nzNativeLibrary.empty()) {
            fs::path loaderSource;
            for (const auto& candidate : {binDir / "runtime" / "nz_nznative_loader.c",
                                          binDir / ".." / "runtime" / "nz_nznative_loader.c",
                                          fs::path("runtime") / "nz_nznative_loader.c"}) {
                std::error_code sourceEc;
                if (fs::is_regular_file(candidate, sourceEc)) { loaderSource = candidate; break; }
            }
            if (loaderSource.empty()) {
                std::cerr << "[nzc] Error: runtime/nz_nznative_loader.c not found.\n";
                return 1;
            }
            nzLoaderObject = tmp.path / "nz_nznative_loader.o";
            if (runCmd(clangCmd({"-O2", "-c", arg(loaderSource), "-o", arg(nzLoaderObject)})) != 0) {
                std::cerr << "[nzc] Failed to compile NZNative loader.\n";
                return 1;
            }
        }
#endif

        // Media libraries beside nzc: link only the ones this program uses (an explicit --link wins).
        std::vector<fs::path> mediaLibs;
        if (winTarget == kWindows) {
            const std::pair<const char*, std::vector<const char*>> media[] = {
                {"nzaudio", {"nz_audio_", "nz_sound_", "nz_image_"}},
                {"nzsqlite", {"nz_sqlite_", "nz_db_", "nz_stmt_"}},
                {"nzvideo", {"nz_video_"}},
                {"nzsecurity", {"nz_sec_"}},
                {"nzzip", {"nz_zip_"}},
            };
            for (const auto& m : media) {
                bool used = false;
                for (const auto& kv : loader.declaredIn)
                    for (const char* prefix : m.second)
                        if (kv.first.rfind(prefix, 0) == 0) used = true;
                for (const auto& given : nativeLinkInputs)
                    if (fs::path(given).filename().string().find(m.first) != std::string::npos) used = false;
                if (!used) continue;
                std::error_code mec;
                const std::string n = m.first;
                // {file to deploy, file to link}: ELF / Mach-O, MSVC build, MinGW build
                const std::pair<std::string, std::string> names[] = {
#if defined(_WIN32)
                    {n + ".dll", n + ".lib"}, {"lib" + n + ".dll", "lib" + n + ".dll.a"},
#elif defined(__APPLE__)
                    {"lib" + n + ".dylib", "lib" + n + ".dylib"},
#else
                    {"lib" + n + ".so", "lib" + n + ".so"},
#endif
                };
                for (const auto& nm : names) {
                    if (fs::is_regular_file(binDir / nm.first, mec) && fs::is_regular_file(binDir / nm.second, mec)) {
                        nativeLinkInputs.push_back(arg(binDir / nm.second));
                        mediaLibs.push_back(binDir / nm.first);
                        break;
                    }
                }
            }
#if defined(_WIN32)
            // nzvideo.dll needs the FFmpeg DLLs shipped beside nzc
            bool video = false;
            for (const auto& lib : mediaLibs)
                if (lib.filename().string().find("nzvideo") != std::string::npos) video = true;
            std::error_code dec;
            if (video)
                for (const auto& e : fs::directory_iterator(binDir, dec)) {
                    const std::string f = e.path().filename().string();
                    if (e.path().extension() == ".dll" && (f.rfind("av", 0) == 0 || f.rfind("sw", 0) == 0))
                        mediaLibs.push_back(e.path());
                }
#endif
        }

        std::cout << "[nzc] Compiling IR to object...\n";
        if (runCmd(clangCmd({"-O2", "-Wno-override-module", "-c", arg(irFile), "-o", arg(objFile)})) != 0) {
            std::cerr << "Failed to compile IR\n";
            return 1;
        }

        std::cout << "[nzc] Linking executable " << exePath.string() << "...\n";
        // Windows needs Winsock (ws2_32) for nz.io HttpServer / sockets.
        std::vector<std::string> link = clangCmd({arg(objFile), arg(runtime)});
        if (!extraObjects.empty()) link.push_back(extraObjects);
#ifdef NZ_ENABLE_NZNATIVE
        if (!nzLoaderObject.empty()) link.push_back(arg(nzLoaderObject));
#endif
        // Native libraries are passed as individual argv entries (never through a shell).
        // NZNative is linked automatically when its shared runtime was built alongside nzc.
        link.insert(link.end(), nativeLinkInputs.begin(), nativeLinkInputs.end());
#ifdef NZ_ENABLE_NZNATIVE
        if (!nzNativeLinkLibrary.empty()) {
#  if defined(__linux__)
            // Only programs that declare nz_* externs should depend on the library (and on WebKitGTK).
            link.insert(link.end(), {"-Wl,--as-needed", arg(nzNativeLinkLibrary), "-Wl,--no-as-needed"});
#  else
            link.push_back(arg(nzNativeLinkLibrary));
#  endif
        }
#endif
#if defined(__linux__)
        if (!nativeLinkInputs.empty()
#ifdef NZ_ENABLE_NZNATIVE
            || !nzNativeLinkLibrary.empty()
#endif
        ) link.push_back("-Wl,-rpath,$ORIGIN");
#elif defined(__APPLE__)
        if (!nativeLinkInputs.empty()
#ifdef NZ_ENABLE_NZNATIVE
            || !nzNativeLinkLibrary.empty()
#endif
        ) link.push_back("-Wl,-rpath,@loader_path");
#endif
#ifndef _WIN32
        if (!stdShared.empty()) {   // find NZStd beside the program
#  if defined(__APPLE__)
            link.push_back("-Wl,-rpath,@loader_path");
#  else
            link.push_back("-Wl,-rpath,$ORIGIN");
#  endif
        }
#endif
        link.insert(link.end(), {"-o", arg(exePath), winTarget ? "-lws2_32" : "-pthread"});
        if (winTarget) {
            link.push_back("-lwinhttp");                            // nz.net HTTPS
            link.push_back("-ladvapi32");                           // OS user name
            if (gnuWindowsTarget) {
                link.push_back("-Wl,--subsystem,windows");          // allocate a console only on console I/O
                link.push_back("-Wl,--entry,mainCRTStartup");
            } else {
                link.push_back("-Wl,/subsystem:windows");           // MSVC-style linker
                link.push_back("-Wl,/entry:mainCRTStartup");
            }
        }
#if defined(__linux__)
        else link.push_back("-ldl");                                // nz.net HTTPS loads libcurl
#endif
#if defined(__linux__) && defined(NZ_ENABLE_NZNATIVE)
        if (!nzLoaderObject.empty()) link.push_back("-ldl");
#endif
        if (runCmd(link) != 0) {
            std::cerr << "Link failed\n";
            return 1;
        }
#ifdef NZ_ENABLE_NZNATIVE
        if (!nzNativeLibrary.empty()) {
            std::error_code copyEc;
            fs::path destination = exePath;
            destination.replace_filename(nzNativeLibrary.filename());
            fs::copy_file(nzNativeLibrary, destination, fs::copy_options::overwrite_existing, copyEc);
            if (copyEc) {
                std::cerr << "[nzc] Warning: could not copy NZNative runtime to "
                          << destination.string() << ": " << copyEc.message() << "\n";
            } else {
                std::cout << "[nzc] Deployed " << destination.string() << "\n";
            }
        }
#endif

        for (const auto& lib : mediaLibs) {
            const fs::path destination = exePath.parent_path() / lib.filename();
            std::error_code copyEc;
            if (fs::equivalent(lib, destination, copyEc)) continue;
            copyEc.clear();
            fs::copy_file(lib, destination, fs::copy_options::overwrite_existing, copyEc);
            if (copyEc) {
                std::cerr << "[nzc] Error: cannot copy " << lib.filename().string() << " next to the program: "
                          << copyEc.message() << "\n";
                return 1;
            }
        }

        if (!stdShared.empty()) {
            fs::path destination = exePath;
            destination.replace_filename(stdShared.filename());
            std::error_code copyEc;
            if (!fs::equivalent(stdShared, destination, copyEc)) {
                copyEc.clear();
                fs::copy_file(stdShared, destination, fs::copy_options::overwrite_existing, copyEc);
                if (copyEc) {
                    std::cerr << "[nzc] Error: cannot copy " << stdShared.filename().string() << " next to the program: "
                              << copyEc.message() << "\n";
                    return 1;
                }
                std::cout << "[nzc] Deployed " << destination.string() << "\n";
            }
        }

        std::error_code ec;
        // "nzc build" and "nzc run": deploy assets/ beside the new program.
        {
            const fs::path from = fs::absolute(fs::path(inputPath), ec).parent_path() / "assets";
            const fs::path to = fs::absolute(exePath, ec).parent_path() / "assets";
            std::error_code aec;
            if (fs::is_directory(from, aec) && !fs::equivalent(from, to, aec)) {
                aec.clear();
                fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::overwrite_existing, aec);
                if (aec) std::cerr << "[nzc] Warning: could not copy assets: " << aec.message() << "\n";
                else std::cout << "[nzc] Deployed " << to.string() << "\n";
            }
        }
        if (emitObj) std::cout << "[nzc] Kept " << objFile.string() << "\n";

        std::cout << "[nzc] Success -> " << exePath.string() << "\n";

        if (runAfter && winTarget != kWindows) {
            std::cout << "[nzc] Cross-compiled: not running on this host.\n";
        } else if (runAfter) {
            std::cout << "[nzc] Running...\n";
            fs::path abs = fs::absolute(exePath, ec);
            // Lets the program find the files stored beside main.nz (images, audio...),
            // whatever directory "nzc run" was started from. The working directory is unchanged.
            const std::string appDir = fs::absolute(fs::path(inputPath), ec).parent_path().u8string();
#ifdef _WIN32
            _putenv_s("NZ_APP_DIR", appDir.c_str());
#else
            setenv("NZ_APP_DIR", appDir.c_str(), 1);
#endif
            return runCmd({arg(abs)});
        }
        return 0;
#endif // NZC_CHECK_ONLY
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
}
