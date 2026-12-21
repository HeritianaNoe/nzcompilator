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
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace nz {

class Diagnostics {
public:
    // nzc turns this on: the first error ends the process. Off by default so that the
    // library (unit tests, fuzzer) keeps its error recovery and collects every error.
    static bool& stopAtFirstError() { static bool stop = false; return stop; }

    // Call right after an error has been printed.
    static void errorReported() {
        if (!stopAtFirstError()) return;
        std::cerr << "1 error - compilation stopped" << std::endl;
        std::exit(1);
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
            case TokenType::Eof:
            case TokenType::Error:         return 1;
            default:                       return t.lexeme.empty() ? 1 : int(t.lexeme.size());
        }
    }

    // "file:line:col: severity: message" (+ source excerpt when the file is registered).
    static std::string format(const Token& at, const std::string& severity, const std::string& message,
                              int span = 0) {
        std::string out = fileName(at.file) + ":" + std::to_string(at.line) + ":" +
                          std::to_string(at.column) + ": " + severity + ": " + message;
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
