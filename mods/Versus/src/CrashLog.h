#pragma once

// Debug aid: on an access violation, append the faulting address, registers and the code
// addresses found on the stack to versus-crash.log. Addresses are printed as if the game were
// loaded at 0x140000000, so they can be pasted into Ghidra. Never handles the exception.

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>

namespace crashlog {

inline LONG CALLBACK Handler(EXCEPTION_POINTERS* p_Info) {
    static std::atomic<int> s_Count = 0;
    const auto* r = p_Info->ExceptionRecord;
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION && r->ExceptionCode != EXCEPTION_ILLEGAL_INSTRUCTION &&
        r->ExceptionCode != 0xC0000409) return EXCEPTION_CONTINUE_SEARCH;
    if (s_Count++ >= 8) return EXCEPTION_CONTINUE_SEARCH;

    const auto s_Game = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    HMODULE s_Self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&Handler), &s_Self);
    const auto s_Mod = reinterpret_cast<uintptr_t>(s_Self);
    FILE* f = std::fopen("versus-crash.log", "a");
    if (!f) return EXCEPTION_CONTINUE_SEARCH;

    auto s_Print = [&](const char* p_Label, uintptr_t a) {
        if (a >= s_Game && a < s_Game + 0x5000000) std::fprintf(f, "%s game %llx\n", p_Label, (unsigned long long) (a - s_Game + 0x140000000));
        else if (a >= s_Mod && a < s_Mod + 0x1000000) std::fprintf(f, "%s Versus.dll+%llx\n", p_Label, (unsigned long long) (a - s_Mod));
        else return false;
        return true;
    };
    const CONTEXT* c = p_Info->ContextRecord;
    std::fprintf(f, "=== exception %08lx thread %lu %s address %llx\n", r->ExceptionCode, GetCurrentThreadId(),
        r->NumberParameters > 1 ? (r->ExceptionInformation[0] == 0 ? "reading" : "writing/executing") : "",
        (unsigned long long) (r->NumberParameters > 1 ? r->ExceptionInformation[1] : 0));
    if (!s_Print("at", c->Rip)) std::fprintf(f, "at %llx (other module)\n", (unsigned long long) c->Rip);
    std::fprintf(f, "rax %llx rbx %llx rcx %llx rdx %llx rsi %llx rdi %llx r8 %llx r9 %llx\n", c->Rax, c->Rbx, c->Rcx, c->Rdx,
        c->Rsi, c->Rdi, c->R8, c->R9);
    MEMORY_BASIC_INFORMATION m;
    if (VirtualQuery(reinterpret_cast<void*>(c->Rsp), &m, sizeof(m))) {
        const auto* s_End = reinterpret_cast<const uintptr_t*>(static_cast<char*>(m.BaseAddress) + m.RegionSize);
        int s_Found = 0;
        for (auto* p = reinterpret_cast<const uintptr_t*>(c->Rsp); p < s_End && s_Found < 40; ++p)
            if (*p > s_Game + 0x1000 && s_Print("  stack", *p)) ++s_Found;
    }
    std::fclose(f);
    return EXCEPTION_CONTINUE_SEARCH;
}

inline void Install() {
    static void* s_Handle = nullptr;
    if (!s_Handle) s_Handle = AddVectoredExceptionHandler(1, &Handler);
}

} // namespace crashlog
