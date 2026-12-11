#pragma once
// Integer literal syntax of .nz (suffix = base letter, written after the digits):
//   42        decimal
//   1010b     binary   (digits 0-1, suffix b / B)
//   1234o     octal    (digits 0-7, suffix o / O)
//   FA21h     hexadecimal (digits 0-9 A-F, suffix h / H); a literal that would start with a letter and
//             has no decimal digit at all (e.g. "beach") is an identifier: write 0beach.. as 0BEACh.
#include <string>

namespace nz {

inline int intLiteralBase(const std::string& s) {
    if (s.empty()) return 10;
    switch (s.back()) {
        case 'h': case 'H': return 16;
        case 'b': case 'B': return 2;
        case 'o': case 'O': return 8;
        default:            return 10;
    }
}

// Returns false when the value does not fit in 64 bits / is malformed.
inline bool parseIntLiteral(const std::string& s, unsigned long long& out, int& base) {
    base = intLiteralBase(s);
    std::string digits = base == 10 ? s : s.substr(0, s.size() - 1);
    try {
        size_t used = 0;
        out = std::stoull(digits, &used, base);
        return used == digits.size();
    } catch (...) { return false; }
}

} // namespace nz
