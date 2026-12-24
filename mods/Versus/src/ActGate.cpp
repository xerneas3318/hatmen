#include "ActGate.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <shared_mutex>
#include <unordered_set>

#include "Scan.h"

namespace actgate {
namespace {

using PerformAct_t = void (*)(uint8_t* p_State);

// The first 16 bytes are whole, position-independent instructions, so they can be moved.
constexpr const char* kPattern = "40 53 48 83 EC 40 48 8B 81 C8 00 00 00 48 8B D9 48 8B 88 80 00 00 00 48 85 C9 74 23 "
                                 "8B 81 E4 00 00 00 A9 FC FF FF FF 75";
constexpr size_t kMoved = 16;
constexpr size_t kJump = 14; // jmp [rip+0]; dq target

uint8_t* g_Target = nullptr;
uint8_t g_Saved[kMoved];
PerformAct_t g_Original = nullptr;
std::shared_mutex g_Mutex;
std::unordered_set<const void*> g_Held;
std::atomic<uint64_t> g_Skipped = 0;

void WriteJump(uint8_t* p_At, const void* p_To) {
    const uint8_t s_Op[6] = { 0xFF, 0x25, 0, 0, 0, 0 };
    std::memcpy(p_At, s_Op, 6);
    std::memcpy(p_At + 6, &p_To, 8);
}

void Detour(uint8_t* p_State) {
    // state + 0x50 -> actor data, whose first field is the ZActor.
    const auto* s_Data = *reinterpret_cast<void* const* const*>(p_State + 0x50);
    if (s_Data) {
        std::shared_lock s_Lock(g_Mutex);
        if (g_Held.contains(*s_Data)) {
            ++g_Skipped;
            return;
        }
    }
    g_Original(p_State);
}

bool Patch(const uint8_t* p_Bytes, size_t p_Size) {
    DWORD s_Old;
    if (!VirtualProtect(g_Target, p_Size, PAGE_EXECUTE_READWRITE, &s_Old)) return false;
    std::memcpy(g_Target, p_Bytes, p_Size);
    VirtualProtect(g_Target, p_Size, s_Old, &s_Old);
    FlushInstructionCache(GetCurrentProcess(), g_Target, p_Size);
    return true;
}

} // namespace

bool Install(std::string& p_Info) {
    if (g_Target) return true;
    auto* s_Found = reinterpret_cast<uint8_t*>(scan::FindPattern(kPattern));
    if (!s_Found) {
        p_Info = "act function not found; remotely controlled NPCs keep their own AI";
        return false;
    }
    auto* s_Trampoline = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!s_Trampoline) { p_Info = "out of memory"; return false; }
    std::memcpy(g_Saved, s_Found, kMoved);
    std::memcpy(s_Trampoline, s_Found, kMoved);
    WriteJump(s_Trampoline + kMoved, s_Found + kMoved);
    g_Original = reinterpret_cast<PerformAct_t>(s_Trampoline);

    uint8_t s_Jump[kMoved];
    std::memset(s_Jump, 0x90, sizeof(s_Jump));
    WriteJump(s_Jump, reinterpret_cast<const void*>(&Detour));
    static_assert(kJump <= kMoved);
    g_Target = s_Found;
    if (!Patch(s_Jump, sizeof(s_Jump))) { g_Target = nullptr; p_Info = "could not patch"; return false; }
    p_Info = "act gate installed";
    return true;
}

void Uninstall() {
    if (g_Target) Patch(g_Saved, kMoved); // the trampoline is left allocated: a call may still be inside it
    g_Target = nullptr;
    Clear();
}

void Hold(ZActor* p_Actor, bool p_Hold) {
    if (!p_Actor) return;
    std::unique_lock s_Lock(g_Mutex);
    if (p_Hold) g_Held.insert(p_Actor);
    else g_Held.erase(p_Actor);
}

void Clear() {
    std::unique_lock s_Lock(g_Mutex);
    g_Held.clear();
}

uint64_t SkippedCount() { return g_Skipped; }

} // namespace actgate
