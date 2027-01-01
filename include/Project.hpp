// Project mode: a directory holding build.json.
#pragma once
#include "PackageName.hpp"
#include <cctype>
#include <iostream>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace nzproj {
namespace fs = std::filesystem;

struct Project {
    fs::path dir;
    std::string name, defaultPackage, root = "src", build = "build";
    std::map<std::string, std::vector<fs::path>> packages;   // package -> files
    fs::path rootDir() const { return dir / fs::u8path(root); }
    fs::path buildDir() const { return dir / fs::u8path(build); }
};

// Small JSON reader. Tolerates trailing commas and unquoted words ("project": hello).
struct Value {
    std::string text;
    std::map<std::string, Value> object;
    std::vector<Value> array;
};

class Reader {
    const std::string& s;
    size_t i = 0;
    int depth = 0;
    [[noreturn]] void fail(const std::string& what) const {
        int line = 1;
        for (size_t k = 0; k < i && k < s.size(); ++k) line += s[k] == '\n';
        throw std::runtime_error("build.json line " + std::to_string(line) + ": " + what);
    }
    void skip() { while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i; }
    bool eat(char c) { skip(); if (i < s.size() && s[i] == c) { ++i; return true; } return false; }
    std::string word() {
        skip();
        std::string out;
        if (eat('"')) {
            while (i < s.size() && s[i] != '"') {
                if (s[i] == '\n') fail("unterminated string");
                if (s[i] == '\\' && i + 1 < s.size()) {
                    const char e = s[++i];
                    if (e != '"' && e != '\\' && e != '/') fail("unsupported escape, use / in paths");
                }
                out += s[i++];
            }
            if (!eat('"')) fail("unterminated string");
            return out;
        }
        while (i < s.size() && (std::isalnum(static_cast<unsigned char>(s[i])) || std::string("_-./").find(s[i]) != std::string::npos))
            out += s[i++];
        if (out.empty()) fail("value expected");
        return out;
    }
public:
    explicit Reader(const std::string& text) : s(text) {
        if (s.compare(0, 3, "\xEF\xBB\xBF") == 0) i = 3;     // UTF-8 BOM (Notepad)
    }
    Value value() {
        Value v;
        if (++depth > 16) fail("too deeply nested");
        if (eat('{')) {
            while (!eat('}')) {
                const std::string key = word();
                if (!eat(':')) fail("':' expected after \"" + key + "\"");
                v.object[key] = value();
                if (!eat(',')) { if (!eat('}')) fail("',' or '}' expected"); break; }
            }
        } else if (eat('[')) {
            while (!eat(']')) {
                v.array.push_back(value());
                if (!eat(',')) { if (!eat(']')) fail("',' or ']' expected"); break; }
            }
        } else v.text = word();
        --depth;
        return v;
    }
};

// A sub-directory strictly inside the project: relative, no "..", not ".".
inline bool isInside(const std::string& p) {
    const fs::path path = fs::u8path(p);
    if (p.empty() || path.has_root_path()) return false;
    for (const auto& part : path)
        if (part == "..") return false;
    const fs::path n = path.lexically_normal();
    return !n.empty() && n != ".";
}

inline Project load(const fs::path& dir) {
    std::ifstream in(dir / "build.json", std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + (dir / "build.json").string());
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();
    Value json = Reader(text).value();

    Project p;
    p.dir = dir;
    auto get = [&](const char* key, std::string& out) {
        const auto it = json.object.find(key);
        if (it != json.object.end()) out = it->second.text;
    };
    get("project", p.name);
    get("defaultPackage", p.defaultPackage);
    get("root", p.root);
    get("build", p.build);
    if (p.name.empty() || p.name.find_first_of("/\\:") != std::string::npos || p.name[0] == '.')
        throw std::runtime_error("build.json: \"project\" must be a simple name");
    if (!nz::isValidPackageName(p.defaultPackage))
        throw std::runtime_error("build.json: \"defaultPackage\" must contain only lowercase letters a-z, separated by dots");
    if (!isInside(p.root) || !isInside(p.build))
        throw std::runtime_error("build.json: \"root\" and \"build\" must be sub-directories of the project");
    // "build" is emptied by nzc clear: it must never overlap the sources
    const fs::path r = fs::u8path(p.root).lexically_normal(), b = fs::u8path(p.build).lexically_normal();
    if (*r.begin() == *b.begin())
        throw std::runtime_error("build.json: \"build\" must not overlap \"root\"");
    for (const Value& entry : json.object["packages"].array) {
        const auto name = entry.object.find("package"), path = entry.object.find("path");
        if (name == entry.object.end() || path == entry.object.end())
            throw std::runtime_error("build.json: each package needs \"package\" and \"path\"");
        const std::string& packageName = name->second.text;
        if (!nz::isValidPackageName(packageName))
            throw std::runtime_error("build.json: package names must contain only lowercase letters a-z, separated by dots");
        if (packageName != p.defaultPackage &&
            packageName.compare(0, p.defaultPackage.size() + 1, p.defaultPackage + ".") != 0)
            throw std::runtime_error("build.json: package \"" + packageName + "\" must be \"" +
                                     p.defaultPackage + "\" or a subpackage of it");
        if (!isInside(path->second.text))
            throw std::runtime_error("build.json: package paths must be files inside \"root\"");
        std::string packageDir = packageName == p.defaultPackage
            ? "" : packageName.substr(p.defaultPackage.size() + 1);
        for (char& c : packageDir) if (c == '.') c = '/';
        fs::path expectedDir = packageDir.empty() ? fs::path(".") : fs::u8path(packageDir);
        fs::path actualDir = fs::u8path(path->second.text).parent_path().lexically_normal();
        if (actualDir.empty()) actualDir = ".";
        if (actualDir != expectedDir)
            throw std::runtime_error("build.json: package \"" + packageName + "\" must be stored under \"" +
                                     (packageDir.empty() ? p.root : p.root + "/" + packageDir) + "\"");
        p.packages[name->second.text].push_back(p.rootDir() / fs::u8path(path->second.text));
    }
    return p;
}

// Empties the build directory (the directory itself is kept).
inline size_t clear(const Project& p) {
    const fs::path out = p.buildDir();
    if (!fs::exists(out)) return 0;
    // a link (or junction) could point outside the project: compare the resolved path
    const fs::path expected = fs::canonical(p.dir) / fs::u8path(p.build).lexically_normal();
    if (!fs::equivalent(out, expected) || fs::canonical(out) != fs::canonical(expected.parent_path()) / expected.filename())
        throw std::runtime_error("refusing to clear " + out.string() + ": it is a link");
    std::vector<fs::path> items;
    for (const auto& e : fs::directory_iterator(out)) items.push_back(e.path());
    for (const auto& item : items) fs::remove_all(item);
    return items.size();
}

// nzc create <name>
inline void create(const std::string& name) {
    bool ok = !name.empty() && (std::isalpha(static_cast<unsigned char>(name[0])) || name[0] == '_');
    for (char c : name) ok = ok && (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-');
    if (!ok || name == "nz") throw std::runtime_error("invalid project name '" + name + "' (letters, digits, _ and -)");
    std::string pkg = name;
    for (char& c : pkg) if (c == '-') c = '_';
    if (!nz::isValidPackageName(pkg))
        throw std::runtime_error("invalid project name '" + name +
                                 "' (the generated package must contain only lowercase letters a-z)");
    const fs::path dir = name;
    if (fs::exists(dir)) throw std::runtime_error("'" + name + "' already exists");
    fs::create_directories(dir / "src");
    fs::create_directories(dir / "build");
    auto write = [&](const char* file, const std::string& content) {
        std::ofstream out(dir / file);
        if (!(out << content)) throw std::runtime_error(std::string("cannot write ") + file);
        std::cout << "  " << name << "/" << file << "\n";
    };
    write("build.json",
          "{\n  \"project\": \"" + name + "\",\n  \"version\": \"1.0.0.0\",\n  \"root\": \"src\",\n"
          "  \"defaultPackage\": \"" + pkg + "\",\n  \"packages\": [],\n  \"build\": \"build\"\n}\n");
    std::string libs;
    for (const char* l : {"math", "net", "json", "xml", "security", "io", "system", "exception", "collections"})
        libs += std::string(libs.empty() ? "" : ",\n") + "    \"" + l + "\": \"lib/nz/" + l + ".nz\"";
    write("nzc.json",
          "{\n  \"version\": \"0.1.4.937\",\n  \"packageRoots\": [\n    \"lib\"\n  ],\n"
          "  \"defaultPackage\": \"nz\",\n  \"stdLibs\": {\n" + libs + "\n  }\n}\n");
    write("readme.md", "Project " + name + "\n");
    write("src/main.nz", "// " + name + "\npackage " + pkg + ";\n\nwrite(\"Hello from NZ language!\");\n");
}
}  // namespace nzproj
