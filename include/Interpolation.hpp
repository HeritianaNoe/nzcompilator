#pragma once
// Splits a raw string literal into text parts {false, text} and embedded expressions {true, source}.
// Shared by the semantic analyzer (which checks the expressions) and by codegen.
#include <string>
#include <utility>
#include <vector>

namespace nz {

inline std::vector<std::pair<bool, std::string>> splitInterpolation(const std::string& s,
                                                                bool* unterminated = nullptr,
                                                                std::vector<size_t>* exprOffsets = nullptr) {
    std::vector<std::pair<bool, std::string>> parts;
    std::string cur;
    int depth = 0;
    char inner = 0;  // quote of a string literal nested inside {...}
    for (size_t i = 0; i < s.size(); ++i) {
        char ch = s[i];
        if (inner) {  // copied verbatim: the expression lexer reads its escapes and braces
            cur.push_back(ch);
            if (ch == '\\' && i + 1 < s.size()) cur.push_back(s[++i]);
            else if (ch == inner) inner = 0;
            continue;
        }
        if (ch == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            if (depth > 0) {
                if (n != '"' && n != '\'') cur.push_back('\\');
                cur.push_back(n);
                continue;
            }
            switch (n) {
                case 'n': cur.push_back('\n'); break;
                case 't': cur.push_back('\t'); break;
                case 'r': cur.push_back('\r'); break;
                case '\\': case '"': case '\'': case '{': case '}': cur.push_back(n); break;
                default: cur.push_back('\\'); cur.push_back(n); break;
            }
            continue;
        }
        if (depth == 0) {
            // `{"`, `{'` and `{}` are JSON-like text, not an interpolation
            size_t k = i + 1;
            while (k < s.size() && (s[k] == ' ' || s[k] == '\\')) ++k;
            const bool jsonBrace = ch == '{' && k < s.size() && (s[k] == '"' || s[k] == '\'' || s[k] == '}');
            if (ch == '{' && !jsonBrace) {
                if (!cur.empty()) { parts.push_back({false, cur}); cur.clear(); }
                depth = 1;
                if (exprOffsets) exprOffsets->push_back(i + 1);  // position of the source in `s`
            } else {
                cur.push_back(ch);
            }
        } else {
            if (ch == '"' || ch == '\'') { inner = ch; cur.push_back(ch); }
            else if (ch == '{') { ++depth; cur.push_back(ch); }
            else if (ch == '}') {
                if (--depth == 0) { parts.push_back({true, cur}); cur.clear(); }
                else cur.push_back(ch);
            } else cur.push_back(ch);
        }
    }
    // `{a` never closed is an error; a lone "{" (possibly followed by blanks) stays plain text
    if (unterminated) *unterminated = depth > 0 && cur.find_first_not_of(" \t\r\n") != std::string::npos;
    if (!cur.empty() || depth > 0) parts.push_back({false, (depth ? "{" : "") + cur});
    return parts;
}

} // namespace nz
