#pragma once
// Integer literal syntax of .nz (prefix = base, written before the digits):
//   255          decimal
//   0xff         hexadecimal (digits 0-9 a-f A-F)
//   0b11111111   binary      (digits 0-1)
//   0o377        octal       (digits 0-7)
// The prefix letter is lowercase only.
#include <string>

namespace nz {

inline int intLiteralBase(const std::string& s) {
    if (s.size() < 2 || s[0] != '0') return 10;
    switch (s[1]) {
        case 'x': return 16;
        case 'b': return 2;
        case 'o': return 8;
        default:  return 10;
    }
}

// Returns false when the value does not fit in 64 bits / is malformed.
inline bool parseIntLiteral(const std::string& s, unsigned long long& out, int& base) {
    base = intLiteralBase(s);
    std::string digits = base == 10 ? s : s.substr(2);
    try {
        size_t used = 0;
        out = std::stoull(digits, &used, base);
        return used == digits.size();
    } catch (...) { return false; }
}

} // namespace nz
