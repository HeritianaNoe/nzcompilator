#pragma once
#include <string>

namespace nz {

inline bool isValidPackageName(const std::string& name) {
    bool segmentHasLetter = false;
    for (unsigned char c : name) {
        if (c == '.') {
            if (!segmentHasLetter) return false;
            segmentHasLetter = false;
        } else if (c >= 'a' && c <= 'z') {
            segmentHasLetter = true;
        } else {
            return false;
        }
    }
    return segmentHasLetter;
}

} // namespace nz
