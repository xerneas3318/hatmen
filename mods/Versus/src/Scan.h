#pragma once

// Minimal code-pattern scanner over the game executable's executable sections.
// Pattern syntax: "40 55 ?? 57" (hex bytes, ?? = wildcard).

#ifdef __APPLE__
// The Mac version is made for one exact game build and knows its addresses.
#include "Mac.h"
#include "../_gen/Symbols.inc"
#else

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace scan {

inline uintptr_t FindPattern(const std::string& p_Pattern) {
    std::vector<int> s_Bytes;
    std::istringstream s_Stream(p_Pattern);
    std::string s_Token;
    while (s_Stream >> s_Token) s_Bytes.push_back(s_Token == "??" ? -1 : std::stoi(s_Token, nullptr, 16));
    if (s_Bytes.empty()) return 0;

    const auto s_Base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto* s_Dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(s_Base);
    const auto* s_Nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(s_Base + s_Dos->e_lfanew);
    const IMAGE_SECTION_HEADER* s_Section = IMAGE_FIRST_SECTION(s_Nt);

    for (WORD i = 0; i < s_Nt->FileHeader.NumberOfSections; ++i, ++s_Section) {
        if (!(s_Section->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        const auto* s_Start = reinterpret_cast<const uint8_t*>(s_Base + s_Section->VirtualAddress);
        const size_t s_Size = s_Section->Misc.VirtualSize;
        if (s_Size < s_Bytes.size()) continue;
        for (size_t o = 0; o <= s_Size - s_Bytes.size(); ++o) {
            size_t k = 0;
            while (k < s_Bytes.size() && (s_Bytes[k] < 0 || s_Start[o + k] == s_Bytes[k])) ++k;
            if (k == s_Bytes.size()) return reinterpret_cast<uintptr_t>(s_Start + o);
        }
    }
    return 0;
}

} // namespace scan

#endif
