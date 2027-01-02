#pragma once
// Fully qualified type names: org.a.user.User and org.b.user.User may coexist.
// The first package that declares "User" keeps that name inside the compiler; every other one
// gets a unique internal name. Each source file is rewritten to internal names before semantic
// analysis, so the analyzer and the code generator still see one flat, conflict-free namespace.
#include "Diagnostics.hpp"
#include <cctype>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace nz {

class Qualifier {
public:
    struct Word { size_t pos; std::string text; };     // identifier, or "." / other punctuation

    static bool isIdent(const Word& w) {
        const unsigned char c = w.text[0];
        return std::isalpha(c) || c == '_';
    }

    // Significant words of a source: comments and string text are skipped, {expressions} are kept.
    static std::vector<Word> words(const std::string& s) {
        std::vector<Word> out;
        code(s, 0, out, false);
        return out;
    }

    static std::set<std::string> localTypes(const std::vector<Word>& w) {
        std::set<std::string> names;
        for (size_t i = 0; i + 1 < w.size(); ++i)
            if ((w[i].text == "class" || w[i].text == "struct" || w[i].text == "interface" ||
                 w[i].text == "enum") && isIdent(w[i + 1]))
                names.insert(w[i + 1].text);
        return names;
    }

    // Packages this file may write in front of a type: its own one and the ones it imports.
    static std::set<std::string> visible(const std::vector<Word>& w, const std::string& own) {
        std::set<std::string> pkgs{own};
        for (size_t i = 0; i + 1 < w.size(); ++i) {
            if (w[i].text != "import" || !isIdent(w[i + 1])) continue;
            std::string name = w[i + 1].text;
            for (size_t k = i + 2; k + 1 < w.size() && w[k].text == "."; k += 2) name += "." + w[k + 1].text;
            pkgs.insert(name);
        }
        return pkgs;
    }

    void declare(const std::string& type, const std::string& pkg) {
        auto& owners = types[type];
        if (owners.count(pkg)) return;
        if (owners.empty()) { owners[pkg] = type; return; }
        const std::string internal = mangle(pkg + "." + type);
        owners[pkg] = internal;
        Diagnostics::displayNames()[internal] = pkg + "." + type;
    }

    // Before the imports are known: org.a.user.User becomes one identifier of the same length.
    static std::string placeholders(const std::string& source, const std::string& own) {
        const auto w = words(source);
        const auto pkgs = visible(w, own);
        std::string out = source;
        for (size_t i = 0; i < w.size(); ++i) {
            size_t end; std::string pkg, type;
            if (!qualified(w, i, pkgs, end, pkg, type)) continue;
            const size_t from = w[i].pos, len = w[end].pos + w[end].text.size() - from;
            std::string id = mangle(pkg + "." + type);
            if (id.size() <= len) out.replace(from, len, id + std::string(len - id.size(), ' '));
            i = end;
        }
        return out;
    }

    // After the imports are loaded. Returns false (error printed) for an ambiguous or unknown name.
    bool resolve(const std::string& source, const std::string& own, int fileId, std::string& out) const {
        const auto w = words(source);
        const auto pkgs = visible(w, own);
        const auto local = localTypes(w);
        struct Edit { size_t from, len; std::string text; };
        std::vector<Edit> edits;
        for (size_t i = 0; i < w.size(); ++i) {
            if (!isIdent(w[i])) continue;
            size_t end; std::string pkg, type;
            if (qualified(w, i, pkgs, end, pkg, type)) {
                std::string internal = type;        // built-in types (Thread, List...) have no owner
                const auto t = types.find(type);
                if (t != types.end()) {
                    const auto o = t->second.find(pkg);
                    if (o == t->second.end())
                        return fail(source, w[i].pos, fileId, "package \"" + pkg + "\" has no type '" + type + "'");
                    internal = o->second;
                }
                const size_t from = w[i].pos, len = w[end].pos + w[end].text.size() - from;
                // padded on the left so that the column of the type name does not move
                edits.push_back({from, len, std::string(len > internal.size() ? len - internal.size() : 0, ' ') + internal});
                i = end;
                continue;
            }
            if (i > 0 && w[i - 1].text == ".") continue;     // member name
            const auto t = types.find(w[i].text);
            if (t == types.end()) continue;
            const auto& owners = t->second;
            const std::string* internal = nullptr;
            const auto mine = owners.find(own);
            if (mine != owners.end()) internal = &mine->second;
            else if (!local.count(w[i].text)) {
                std::vector<std::string> found;
                for (const auto& o : owners) if (pkgs.count(o.first)) found.push_back(o.first);
                if (found.empty()) for (const auto& o : owners) found.push_back(o.first);
                if (found.size() > 1)
                    return fail(source, w[i].pos, fileId, "'" + w[i].text + "' is ambiguous: write the full name " +
                                found[0] + "." + w[i].text + " or " + found[1] + "." + w[i].text);
                internal = &owners.at(found[0]);
            }
            if (internal && *internal != w[i].text) edits.push_back({w[i].pos, w[i].text.size(), *internal});
        }
        out = source;
        for (auto e = edits.rbegin(); e != edits.rend(); ++e) out.replace(e->from, e->len, e->text);
        return true;
    }

private:
    std::map<std::string, std::map<std::string, std::string>> types;   // type -> package -> internal

    static std::string mangle(std::string s) {
        for (char& c : s) if (!std::isalnum(static_cast<unsigned char>(c))) c = '_';
        if (!std::isalpha(static_cast<unsigned char>(s[0]))) return "P" + s;
        s[0] = char(std::toupper(static_cast<unsigned char>(s[0])));
        return s;
    }

    // w[i..end] is "<visible package>.<Type>"
    static bool qualified(const std::vector<Word>& w, size_t i, const std::set<std::string>& pkgs,
                          size_t& end, std::string& pkg, std::string& type) {
        if (!isIdent(w[i]) || (i > 0 && w[i - 1].text == ".")) return false;
        std::string prefix = w[i].text;
        for (size_t k = i + 1; k + 1 < w.size() && w[k].text == "." && isIdent(w[k + 1]); k += 2) {
            const std::string& next = w[k + 1].text;
            if (std::isupper(static_cast<unsigned char>(next[0]))) {
                if (!pkgs.count(prefix)) return false;
                end = k + 1; pkg = prefix; type = next;
                return true;
            }
            prefix += "." + next;
        }
        return false;
    }

    static bool fail(const std::string& s, size_t pos, int fileId, const std::string& message) {
        Token at;
        at.file = fileId; at.line = 1; at.column = 1;
        for (size_t i = 0; i < pos; ++i) { if (s[i] == '\n') { ++at.line; at.column = 1; } else ++at.column; }
        size_t n = 0;
        while (pos + n < s.size() && (std::isalnum(static_cast<unsigned char>(s[pos + n])) || s[pos + n] == '_')) ++n;
        std::cerr << Diagnostics::format(at, "error", message, int(n)) << "\n";
        return false;
    }

    // Scans code from i; inside an interpolation, returns after the closing '}'.
    static size_t code(const std::string& s, size_t i, std::vector<Word>& out, bool interpolation) {
        int depth = 0;
        while (i < s.size()) {
            const char c = s[i];
            if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') {
                while (i < s.size() && s[i] != '\n') ++i;
            } else if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
                const size_t e = s.find("*/", i + 2);
                i = e == std::string::npos ? s.size() : e + 2;
            } else if (c == 'r' && (s.compare(i + 1, 3, "\"\"\"") == 0 || s.compare(i + 1, 3, "'''") == 0)) {
                const size_t e = s.find(s.substr(i + 1, 3), i + 4);
                i = e == std::string::npos ? s.size() : e + 3;
            } else if (interpolation && c == '\\' && i + 1 < s.size() && (s[i + 1] == '"' || s[i + 1] == '\'')) {
                const size_t e = s.find(s.substr(i, 2), i + 2);     // \"nested\" string
                i = e == std::string::npos ? s.size() : e + 2;
            } else if (c == '"' || c == '\'') {
                i = text(s, i + 1, c, out);
            } else if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
                size_t e = i;
                while (e < s.size() && (std::isalnum(static_cast<unsigned char>(s[e])) || s[e] == '_')) ++e;
                out.push_back({i, s.substr(i, e - i)});
                i = e;
            } else {
                if (interpolation && c == '{') ++depth;
                if (interpolation && c == '}' && depth-- == 0) return i + 1;
                if (!std::isspace(static_cast<unsigned char>(c))) out.push_back({i, std::string(1, c)});
                ++i;
            }
        }
        return i;
    }

    // String body; same interpolation rule as splitInterpolation().
    static size_t text(const std::string& s, size_t i, char quote, std::vector<Word>& out) {
        while (i < s.size() && s[i] != quote && s[i] != '\n') {
            if (s[i] == '\\') { i += 2; continue; }
            if (s[i] == '{') {
                size_t k = i + 1;
                while (k < s.size() && (s[k] == ' ' || s[k] == '\\')) ++k;
                if (k < s.size() && s[k] != '"' && s[k] != '\'' && s[k] != '}') {
                    out.push_back({i, "{"});
                    i = code(s, i + 1, out, true);
                    out.push_back({i, "}"});
                    continue;
                }
            }
            ++i;
        }
        out.push_back({i, "\""});
        return i + 1;
    }
};

} // namespace nz
