#pragma once
// Compiler diagnostics: "file:line:col: error: message" + the offending source line with a caret.
//
//   main.nz:5:20: error: unterminated string literal: missing closing '
//        5 |     string[] s = ['qwerty];
//          |                   ^~~~~~~~~
//
// Every Token carries the id of its file (Token::file); the driver registers each source text
// once with Diagnostics::registerFile() so that any stage (lexer, parser, semantic analysis)
// can print the same, uniform message.
#include "Token.hpp"
#include "ErrorCodes.hpp"
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace nz {

class Diagnostics {
public:
    // nzc sets the limit (--max-errors, default 1; 0 = no limit). The library keeps 0 so that
    // unit tests and the fuzzer collect every error.
    static int& maxErrors() { static int max = 0; return max; }
    // True when nzc drives: errors are printed as soon as they are found.
    static bool& immediate() { static bool on = false; return on; }
    static int& errorCount() { static int n = 0; return n; }
    static bool& json() { static bool on = false; return on; }

    static void summary() {
        if (!json())
            std::cerr << errorCount() << (errorCount() == 1 ? " error" : " errors")
                      << " - compilation stopped" << std::endl;
    }

    // Call right after an error has been printed.
    static void errorReported() {
        ++errorCount();
        if (maxErrors() > 0 && errorCount() >= maxErrors()) { summary(); std::exit(1); }
    }

    static std::string jsonString(const std::string& s) {
        std::string out = "\"";
        for (unsigned char c : s) {
            if (c == '"' || c == '\\') { out += '\\'; out += char(c); }
            else if (c == '\n') out += "\\n";
            else if (c < 0x20) { char buf[8]; std::snprintf(buf, sizeof buf, "\\u%04x", c); out += buf; }
            else out += char(c);
        }
        return out + "\"";
    }

    // One JSON object per line. line / column are 1-based (0 = no position); columns count bytes.
    static std::string jsonLine(const std::string& file, int line, int column, int span,
                                const std::string& severity, const std::string& message) {
        return "{\"file\":" + jsonString(file) + ",\"line\":" + std::to_string(line) +
               ",\"column\":" + std::to_string(column) +
               ",\"endColumn\":" + std::to_string(column + span) +
               ",\"severity\":" + jsonString(severity) +
               ",\"code\":" + jsonString(severity == "error" ? errorCodeFor(message) : "") +
               ",\"message\":" + jsonString(message) + "}";
    }

    // Internal name -> name shown to the user (org.b.user.User, see Qualify.hpp).
    static std::map<std::string, std::string>& displayNames() {
        static std::map<std::string, std::string> names;
        return names;
    }

    static std::string readable(std::string message) {
        for (const auto& n : displayNames())
            for (size_t p = message.find(n.first); p != std::string::npos; p = message.find(n.first, p + n.second.size()))
                message.replace(p, n.first.size(), n.second);
        return message;
    }

    // A driver error that has no source position.
    static std::string plain(const std::string& file, const std::string& message) {
        if (json()) return jsonLine(file, 0, 0, 0, "error", message);
        return (file.empty() ? std::string("[nzc]") : file + ":") + (file.empty() ? " " : " ") +
               "error[" + errorCodeFor(message) + "]: " + message;
    }

    // Registers a source file and returns its id (>= 1). Registering the same path twice
    // returns the same id and refreshes the stored text.
    static int registerFile(const std::string& path, const std::string& source) {
        auto& files = registry();
        for (size_t i = 0; i < files.size(); ++i)
            if (files[i].path == path) { files[i].lines = splitLines(source); return int(i) + 1; }
        files.push_back({path, splitLines(source)});
        return int(files.size());
    }

    static std::string fileName(int id) {
        auto& files = registry();
        if (id <= 0 || id > int(files.size())) return "<input>";
        return files[id - 1].path;
    }

    // Text of a 1-based line ("" when unknown). No trailing '\r' / '\n'.
    static std::string sourceLine(int id, int line) {
        auto& files = registry();
        if (id <= 0 || id > int(files.size()) || line < 1 || line > int(files[id - 1].lines.size())) return "";
        return files[id - 1].lines[line - 1];
    }

    // Length (in columns) of the token as written in the source.
    static int tokenSpan(const Token& t) {
        switch (t.type) {
            case TokenType::StringLiteral: return int(t.lexeme.size()) + 2;
            case TokenType::RawStringLiteral: return 4;  // r""" (the text spans several lines)
            case TokenType::Eof:
            case TokenType::Error:         return 1;
            default:                       return t.lexeme.empty() ? 1 : int(t.lexeme.size());
        }
    }

    // "file:line:col: severity: message" (+ source excerpt when the file is registered).
    static std::string format(const Token& at, const std::string& severity, const std::string& rawMessage,
                              int span = 0) {
        const std::string message = readable(rawMessage);
        if (json())
            return jsonLine(fileName(at.file), at.line, at.column, span > 0 ? span : tokenSpan(at),
                            severity, message);
        std::string label = severity;
        if (severity == "error") label += std::string("[") + errorCodeFor(message) + "]";
        std::string out = fileName(at.file) + ":" + std::to_string(at.line) + ":" +
                          std::to_string(at.column) + ": " + label + ": " + message;
        std::string src = sourceLine(at.file, at.line);
        if (src.empty() && at.type != TokenType::Eof) return out;
        if (span <= 0) span = tokenSpan(at);
        std::string num = std::to_string(at.line);
        std::string gutter(num.size(), ' ');
        // A tab in the source line is copied as a tab in the caret line so both stay aligned.
        std::string pad;
        int col = at.column > 0 ? at.column - 1 : 0;
        for (int i = 0; i < col && i < int(src.size()); ++i) {
            unsigned char c = static_cast<unsigned char>(src[i]);
            if (c == '\t') pad += '\t';
            else if ((c & 0xC0) != 0x80) pad += ' ';   // skip UTF-8 continuation bytes
        }
        if (col > int(src.size())) pad.append(size_t(col) - src.size(), ' ');
        std::string marks = "^";
        for (int i = 1; i < span && i < 80; ++i) marks += '~';
        out += "\n " + num + " | " + src + "\n " + gutter + " | " + pad + marks;
        return out;
    }

private:
    struct File { std::string path; std::vector<std::string> lines; };
    static std::vector<File>& registry() { static std::vector<File> files; return files; }

    static std::vector<std::string> splitLines(const std::string& s) {
        std::vector<std::string> lines;
        size_t start = 0;
        while (start <= s.size()) {
            size_t end = s.find('\n', start);
            if (end == std::string::npos) end = s.size();
            std::string l = s.substr(start, end - start);
            if (!l.empty() && l.back() == '\r') l.pop_back();
            lines.push_back(std::move(l));
            start = end + 1;
        }
        return lines;
    }
};

} // namespace nz
