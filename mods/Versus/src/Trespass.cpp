#include "Trespass.h"

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>

#include "Scan.h"

namespace trespass {
namespace {

using Report_t = void (*)(void* p_This, bool p_Trespassing); // sends the "TrespassingEvent"

// The first 18 bytes are whole, position-independent instructions, so they can be moved.
constexpr const char* kPattern = "88 54 24 10 41 56 48 83 EC 50 4C 8B F1 48 89 5C 24 60 48 8D 4C 24 20 48 89 6C 24 78 33 D2 E8";
constexpr size_t kMoved = 18;
constexpr size_t kJump = 14; // jmp [rip+0]; dq target

uint8_t* g_Target = nullptr;
uint8_t g_Saved[kMoved];
Report_t g_Original = nullptr;
std::atomic<bool> g_Active = false;

void WriteJump(uint8_t* p_At, const void* p_To) {
    const uint8_t s_Op[6] = { 0xFF, 0x25, 0, 0, 0, 0 };
    std::memcpy(p_At, s_Op, 6);
    std::memcpy(p_At + 6, &p_To, 8);
}

void Detour(void* p_This, bool p_Trespassing) {
    g_Active = p_Trespassing;
    g_Original(p_This, p_Trespassing);
}

bool Patch(const uint8_t* p_Bytes) {
    DWORD s_Old;
    if (!VirtualProtect(g_Target, kMoved, PAGE_EXECUTE_READWRITE, &s_Old)) return false;
    std::memcpy(g_Target, p_Bytes, kMoved);
    VirtualProtect(g_Target, kMoved, s_Old, &s_Old);
    FlushInstructionCache(GetCurrentProcess(), g_Target, kMoved);
    return true;
}

} // namespace

bool Install() {
    if (g_Target) return true;
    auto* s_Found = reinterpret_cast<uint8_t*>(scan::FindPattern(kPattern));
    if (!s_Found) return false;
    auto* s_Code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!s_Code) return false;
    std::memcpy(g_Saved, s_Found, kMoved);
    std::memcpy(s_Code, s_Found, kMoved);
    WriteJump(s_Code + kMoved, s_Found + kMoved);
    g_Original = reinterpret_cast<Report_t>(s_Code);
    uint8_t s_Jump[kMoved];
    std::memset(s_Jump, 0x90, sizeof(s_Jump));
    WriteJump(s_Jump, reinterpret_cast<const void*>(&Detour));
    g_Target = s_Found;
    if (Patch(s_Jump)) return true;
    g_Target = nullptr;
    return false;
}

void Remove() {
    if (!g_Target) return;
    Patch(g_Saved); // the moved instructions stay allocated: a call may still be inside them
    g_Target = nullptr;
}

void Reset() { g_Active = false; }
bool Active() { return g_Active; }

} // namespace trespass
