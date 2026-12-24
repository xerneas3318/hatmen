#pragma once

// Byte-exact reimplementation of Glacier's TCheatProtect<T> (for T up to 7 bytes, e.g. float).
// The SDK's TCheatProtect::Set/Get rely on union type-punning and miscompile at -O2, so the
// mod uses these instead. Layout (16 bytes):
//   [0..7]  scrambled value (value bytes, zero padding, last byte = checksum key)
//   [8..15] scrambled pointer to a uint32 FNV-1a checksum of the unscrambled value bytes
// Scrambling: b[i] ^= key + b[i+1] (b[i+1] already scrambled); the last byte is XORed with key.

#include <cstdint>
#include <cstring>

namespace cheatprotect {

inline uint32_t Fnv1a(const uint8_t* p_Data, size_t p_Len) {
    uint32_t h = 0x811c9dc5u;
    for (size_t i = 0; i < p_Len; ++i) {
        h ^= p_Data[i];
        h *= 0x1000193u;
    }
    return h;
}

inline uint32_t* ChecksumPtr(const uint8_t (&b)[16]) {
    uint8_t d[8];
    const uint8_t s_ValueKey = b[0];
    for (int i = 8; i < 16; ++i)
        d[i - 8] = i < 15 ? static_cast<uint8_t>(b[i] ^ static_cast<uint8_t>(s_ValueKey + b[i + 1]))
                          : static_cast<uint8_t>(b[i] ^ s_ValueKey);
    uintptr_t s_Ptr;
    std::memcpy(&s_Ptr, d, sizeof(s_Ptr));
    return reinterpret_cast<uint32_t*>(s_Ptr);
}

template <typename T>
T Get(const void* p_Protected) {
    static_assert(sizeof(T) <= 7);
    uint8_t b[16];
    std::memcpy(b, p_Protected, 16);
    const uint32_t* s_Checksum = ChecksumPtr(b);
    const uint8_t s_Key = static_cast<uint8_t>(*s_Checksum & 0xFF);
    uint8_t v[8];
    for (int i = 0; i < 8; ++i)
        v[i] = i < 7 ? static_cast<uint8_t>(b[i] ^ static_cast<uint8_t>(s_Key + b[i + 1]))
                     : static_cast<uint8_t>(b[i] ^ s_Key);
    T s_Value;
    std::memcpy(&s_Value, v, sizeof(T));
    return s_Value;
}

template <typename T>
void Set(void* p_Protected, T p_Value) {
    static_assert(sizeof(T) <= 7);
    uint8_t b[16];
    std::memcpy(b, p_Protected, 16);
    uint32_t* s_Checksum = ChecksumPtr(b);

    uint8_t s[16] = {};
    std::memcpy(s, &p_Value, sizeof(T));
    s[7] = 0;
    const uint32_t s_Sum = Fnv1a(s, 8);
    *s_Checksum = s_Sum;
    const uint8_t s_Key = static_cast<uint8_t>(s_Sum & 0xFF);

    s[7] = s_Key;
    for (int i = 6; i >= 0; --i) s[i] ^= static_cast<uint8_t>(s_Key + s[i + 1]);

    const uintptr_t s_Ptr = reinterpret_cast<uintptr_t>(s_Checksum);
    std::memcpy(s + 8, &s_Ptr, 8);
    const uint8_t s_ValueKey = s[0];
    for (int i = 15; i >= 8; --i)
        s[i] ^= i < 15 ? static_cast<uint8_t>(s_ValueKey + s[i + 1]) : s_ValueKey;

    std::memcpy(p_Protected, s, 16);
}

} // namespace cheatprotect
