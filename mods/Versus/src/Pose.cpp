#include "Pose.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <shared_mutex>
#include <string_view>
#include <unordered_map>

#ifdef __APPLE__
#include "Mac.h"
#endif

namespace pose {
namespace {

struct Bone {
    Quat rot;
    float trans[4];
};
static_assert(sizeof(Bone) == 32);

template <typename T>
T At(const void* p_Base, size_t p_Offset) {
    T s_Value;
    std::memcpy(&s_Value, static_cast<const uint8_t*>(p_Base) + p_Offset, sizeof(T));
    return s_Value;
}

// Layouts verified against HITMAN 3.300.1.
#ifdef __APPLE__
constexpr size_t kSlot = 2; // destructors take two entries there
#else
constexpr size_t kSlot = 1;
#endif
constexpr size_t kCharacterAnimator = 0x80; // ZHM5BaseCharacter -> ZHM5Animator*
constexpr size_t kAnimatorIba = 0x18;       // ZHM5Animator -> IBoneAnimator
constexpr size_t kIbaBoneData = 0x80;       // that IBoneAnimator -> ZAnimationBoneData*
constexpr size_t kPoseBones = 0x08, kPoseCount = 0x10;
constexpr size_t kDataDefs = 0x20, kDataCount = 0xB0, kDefSize = 64, kDefName = 28, kDefNameLen = 34;

#ifdef __APPLE__
using UpdateBones_t = void (*)(void*, void*, void*, mac::Matrix, uint64_t, uint64_t, uint64_t); // the matrix travels in v0-v3
#else
using UpdateBones_t = void (*)(void*, void*, void*, void*, uint64_t, uint64_t, uint64_t, uint64_t);
#endif
void** g_Vtable = nullptr;
UpdateBones_t g_Original = nullptr;

using BoneMap = std::array<int16_t, kBoneCount>; // body bone -> skeleton index, -1 if absent
struct Captured {
    Pose pose;
    bool valid = false;
};

std::shared_mutex g_Mutex;
std::unordered_map<const void*, std::shared_ptr<const BoneMap>> g_Maps;
std::unordered_map<Key, Captured> g_Captures;
std::unordered_map<Key, std::shared_ptr<const Pose>> g_Puppets;
std::atomic<uint64_t> g_Applied = 0;

bool InGameModule(const void* p_Ptr) {
#ifdef __APPLE__
    return mac::InGame(p_Ptr);
#else
    static const auto s_Base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    static const size_t s_Size = [] {
        const auto* d = reinterpret_cast<const IMAGE_DOS_HEADER*>(s_Base);
        return static_cast<size_t>(
            reinterpret_cast<const IMAGE_NT_HEADERS64*>(s_Base + d->e_lfanew)->OptionalHeader.SizeOfImage);
    }();
    const auto p = reinterpret_cast<uintptr_t>(p_Ptr);
    return p >= s_Base && p < s_Base + s_Size;
#endif
}

std::shared_ptr<const BoneMap> MapFor(const void* p_BoneData) {
    {
        std::shared_lock s_Lock(g_Mutex);
        if (const auto it = g_Maps.find(p_BoneData); it != g_Maps.end()) return it->second;
    }
    auto s_Map = std::make_shared<BoneMap>();
    s_Map->fill(-1);
    const auto* s_Defs = At<const uint8_t*>(p_BoneData, kDataDefs);
    const auto s_Count = At<uint32_t>(p_BoneData, kDataCount);
    if (s_Defs && s_Count <= 2048) {
        std::unordered_map<std::string_view, int16_t> s_Names;
        for (uint32_t i = 0; i < s_Count; ++i) {
            const char* n = reinterpret_cast<const char*>(s_Defs + i * kDefSize + kDefName);
            s_Names.try_emplace(std::string_view(n, strnlen(n, kDefNameLen)), static_cast<int16_t>(i));
        }
        for (size_t i = 0; i < kBoneCount; ++i)
            if (const auto it = s_Names.find(kBodyBones[i]); it != s_Names.end()) (*s_Map)[i] = it->second;
    }
    std::unique_lock s_Lock(g_Mutex);
    return g_Maps.try_emplace(p_BoneData, s_Map).first->second;
}

const size_t kPelvis = [] {
    for (size_t i = 0; i < kBoneCount; ++i)
        if (std::string_view(kBodyBones[i]) == "pelvis") return i;
    return size_t(0);
}();

#ifdef __APPLE__
void Detour(void* th, void* p_BoneData, void* p_Pose, mac::Matrix w, uint64_t a, uint64_t b, uint64_t c) {
    g_Original(th, p_BoneData, p_Pose, w, a, b, c);
#else
void Detour(void* th, void* p_BoneData, void* p_Pose, void* w, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    g_Original(th, p_BoneData, p_Pose, w, a, b, c, d);
#endif
    if (!p_BoneData || !p_Pose) return;

    std::shared_ptr<const Pose> s_Puppet;
    bool s_Capture;
    {
        std::shared_lock s_Lock(g_Mutex);
        if (const auto it = g_Puppets.find(th); it != g_Puppets.end()) s_Puppet = it->second;
        s_Capture = g_Captures.contains(th);
    }
    if (!s_Puppet && !s_Capture) return;

    auto* s_Bones = At<Bone*>(p_Pose, kPoseBones);
    const auto s_Count = At<uint32_t>(p_Pose, kPoseCount);
    if (!s_Bones || s_Count != At<uint32_t>(p_BoneData, kDataCount)) return;
    const auto s_Map = MapFor(p_BoneData);

    if (s_Puppet) {
        for (size_t i = 0; i < kBoneCount; ++i)
            if (const int k = (*s_Map)[i]; k >= 0) s_Bones[k].rot = s_Puppet->rot[i];
        if (const int k = (*s_Map)[kPelvis]; k >= 0) std::memcpy(s_Bones[k].trans, s_Puppet->pelvis, 12);
        ++g_Applied;
    }
    if (s_Capture) {
        Pose s_Pose;
        for (size_t i = 0; i < kBoneCount; ++i)
            if (const int k = (*s_Map)[i]; k >= 0) s_Pose.rot[i] = s_Bones[k].rot;
        if (const int k = (*s_Map)[kPelvis]; k >= 0) std::memcpy(s_Pose.pelvis, s_Bones[k].trans, 12);
        std::unique_lock s_Lock(g_Mutex);
        if (const auto it = g_Captures.find(th); it != g_Captures.end()) it->second = { s_Pose, true };
    }
}

bool PatchSlot(void* p_Value) {
#ifdef __APPLE__
    return mac::WriteData(&g_Vtable[kSlot], &p_Value, sizeof(p_Value));
#else
    DWORD s_Old;
    if (!VirtualProtect(&g_Vtable[kSlot], sizeof(void*), PAGE_READWRITE, &s_Old)) return false;
    InterlockedExchangePointer(&g_Vtable[kSlot], p_Value);
    VirtualProtect(&g_Vtable[kSlot], sizeof(void*), s_Old, &s_Old);
    return true;
#endif
}

constexpr float kRange = 0.70710678f;

} // namespace

void Encode(const Pose& p_In, WirePose& p_Out) {
    for (int i = 0; i < 3; ++i)
        p_Out.pelvis[i] = static_cast<int16_t>(std::lround(std::clamp(p_In.pelvis[i], -7.9f, 7.9f) * 4096.f));
    for (size_t i = 0; i < kBoneCount; ++i) {
        float q[4] = { p_In.rot[i].x, p_In.rot[i].y, p_In.rot[i].z, p_In.rot[i].w };
        const float n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
        if (!(n > 1e-6f) || !std::isfinite(n)) { q[0] = q[1] = q[2] = 0; q[3] = 1; }
        else for (float& v : q) v /= n;
        int m = 0;
        for (int k = 1; k < 4; ++k) if (std::fabs(q[k]) > std::fabs(q[m])) m = k;
        const float s = q[m] < 0 ? -1.f : 1.f;
        uint64_t s_Bits = static_cast<uint64_t>(m);
        for (int k = 0; k < 4; ++k) {
            if (k == m) continue;
            const float v = std::clamp(q[k] * s / kRange, -1.f, 1.f) * 0.5f + 0.5f;
            s_Bits = (s_Bits << 15) | static_cast<uint64_t>(std::lround(v * 32767.f));
        }
        for (int k = 0; k < 3; ++k) p_Out.rot[i][k] = static_cast<uint16_t>(s_Bits >> (16 * k));
    }
}

void Decode(const WirePose& p_In, Pose& p_Out) {
    for (int i = 0; i < 3; ++i) p_Out.pelvis[i] = p_In.pelvis[i] / 4096.f;
    for (size_t i = 0; i < kBoneCount; ++i) {
        uint64_t s_Bits = 0;
        for (int k = 0; k < 3; ++k) s_Bits |= static_cast<uint64_t>(p_In.rot[i][k]) << (16 * k);
        const int m = static_cast<int>((s_Bits >> 45) & 3);
        float q[4] {}, s_Sum = 0;
        int s_Shift = 30;
        for (int k = 0; k < 4; ++k) {
            if (k == m) continue;
            q[k] = (static_cast<float>((s_Bits >> s_Shift) & 0x7FFF) / 32767.f * 2.f - 1.f) * kRange;
            s_Sum += q[k] * q[k];
            s_Shift -= 15;
        }
        q[m] = std::sqrt(std::max(0.f, 1.f - s_Sum));
        p_Out.rot[i] = { q[0], q[1], q[2], q[3] };
    }
}

void Blend(const Pose& a, const Pose& b, float t, Pose& p_Out) {
    for (int i = 0; i < 3; ++i) p_Out.pelvis[i] = a.pelvis[i] + (b.pelvis[i] - a.pelvis[i]) * t;
    for (size_t i = 0; i < kBoneCount; ++i) {
        const Quat &p = a.rot[i], &q = b.rot[i];
        const float s = p.x * q.x + p.y * q.y + p.z * q.z + p.w * q.w < 0 ? -t : t, r = 1.f - t;
        Quat o { p.x * r + q.x * s, p.y * r + q.y * s, p.z * r + q.z * s, p.w * r + q.w * s };
        const float n = std::sqrt(o.x * o.x + o.y * o.y + o.z * o.z + o.w * o.w);
        p_Out.rot[i] = n > 1e-6f ? Quat { o.x / n, o.y / n, o.z / n, o.w / n } : q;
    }
}

Key KeyOf(ZHM5BaseCharacter* p_Character) {
    if (!p_Character) return nullptr;
    const auto* s_Animator = At<const uint8_t*>(p_Character, kCharacterAnimator);
    if (!s_Animator) return nullptr;
    const Key s_Key = s_Animator + kAnimatorIba;
    if (g_Vtable && At<void**>(s_Key, 0) != g_Vtable) return nullptr;
    return s_Key;
}

size_t MatchingBones(Key p_Key) {
    const auto* s_Data = p_Key ? At<const void*>(p_Key, kIbaBoneData) : nullptr;
    if (!s_Data) return 0;
    const auto s_Map = MapFor(s_Data);
    return static_cast<size_t>(std::ranges::count_if(*s_Map, [](int16_t k) { return k >= 0; }));
}

bool Install(ZHM5BaseCharacter* p_Character, std::string& p_Info) {
    if (g_Vtable) return true;
    const Key s_Key = KeyOf(p_Character);
    if (!s_Key) { p_Info = "no animator yet"; return false; }
    auto** s_Vtable = At<void**>(s_Key, 0);
    if (!InGameModule(s_Vtable) || !InGameModule(s_Vtable[kSlot])) { p_Info = "unexpected animator layout"; return false; }
    // Prove the skeleton layout before hooking: 47 must have every body bone, by name.
    const auto* s_Data = At<const void*>(s_Key, kIbaBoneData);
    if (!s_Data || !InGameModule(At<void*>(s_Data, 0)) || MatchingBones(s_Key) != kBoneCount) {
        p_Info = "unexpected skeleton layout";
        return false;
    }
    g_Vtable = s_Vtable;
    g_Original = reinterpret_cast<UpdateBones_t>(s_Vtable[kSlot]);
    if (!PatchSlot(reinterpret_cast<void*>(&Detour))) { g_Vtable = nullptr; p_Info = "could not patch vtable"; return false; }
    char s_Text[96];
    std::snprintf(s_Text, sizeof(s_Text), "hooked UpdateBones, %zu body bones, %zu bytes per pose", kBoneCount, sizeof(WirePose));
    p_Info = s_Text;
    return true;
}

void Uninstall() {
    if (g_Vtable) PatchSlot(reinterpret_cast<void*>(g_Original));
    g_Vtable = nullptr;
    ClearAll();
}

void Capture(Key p_Key, bool p_Enabled) {
    if (!p_Key) return;
    std::unique_lock s_Lock(g_Mutex);
    if (p_Enabled) g_Captures.try_emplace(p_Key);
    else g_Captures.erase(p_Key);
}

bool GetCaptured(Key p_Key, Pose& p_Out) {
    std::shared_lock s_Lock(g_Mutex);
    const auto it = g_Captures.find(p_Key);
    if (it == g_Captures.end() || !it->second.valid) return false;
    p_Out = it->second.pose;
    return true;
}

void SetPuppet(Key p_Key, std::shared_ptr<const Pose> p_Pose) {
    if (!p_Key) return;
    std::unique_lock s_Lock(g_Mutex);
    g_Puppets[p_Key] = std::move(p_Pose);
}

void ClearPuppet(Key p_Key) {
    std::unique_lock s_Lock(g_Mutex);
    g_Puppets.erase(p_Key);
}

void ClearAll() {
    std::unique_lock s_Lock(g_Mutex);
    g_Puppets.clear();
    g_Captures.clear();
    g_Maps.clear();
}

uint64_t AppliedCount() { return g_Applied; }

} // namespace pose
