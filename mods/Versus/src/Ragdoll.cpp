#include "Ragdoll.h"
#include "Functions.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "Scan.h"

#include <Glacier/ZActor.h>
#include <Glacier/ZItem.h>
#include <Glacier/ZEntity.h>

class ZSetpieceEntity;

namespace ragdoll {
namespace {

template <typename T>
T At(const void* p_Base, size_t p_Offset) {
    T v;
    std::memcpy(&v, static_cast<const uint8_t*>(p_Base) + p_Offset, sizeof(T));
    return v;
}

const uint8_t* Entity(ZActor* p_Actor) {
    const auto* s_Handler = p_Actor ? At<const uint8_t*>(p_Actor, 0x68) : nullptr;
    return s_Handler ? At<const uint8_t*>(s_Handler, 0xA8) : nullptr;
}

// The parts of an active ragdoll; empty otherwise.
std::pair<void* const*, size_t> Parts(ZActor* p_Actor) {
    const auto* e = Entity(p_Actor);
    if (!e || !e[0x30]) return {};
    const auto* s = At<const uint8_t*>(e, 0x68);
    if (!s) return {};
    const auto s_Capacity = At<uint64_t>(s, 0x18);
    auto* s_Begin = At<void* const*>(s, 0x08);
    size_t n = static_cast<size_t>(At<void* const*>(s, 0x10) - s_Begin);
    if (s_Capacity >> 62 & 1) { // small arrays are stored in place
        s_Begin = reinterpret_cast<void* const*>(s + 8);
        n = s_Capacity & 0xFF;
    }
    if (n == 0 || n > 64) return {};
    return { s_Begin, n };
}

} // namespace

bool IsActive(ZActor* p_Actor) { return Parts(p_Actor).second != 0; }

bool Read(ZActor* p_Actor, Frame& p_Out) {
    const auto [p, n] = Parts(p_Actor);
    p_Out.parts.resize(n);
    for (size_t i = 0; i < n; ++i) std::memcpy(&p_Out.parts[i], static_cast<const uint8_t*>(p[i]) + 0x80, sizeof(Part));
    return n != 0;
}

float Apply(ZActor* p_Actor, const Frame& p_Frame) {
    const auto [p, n] = Parts(p_Actor);
    if (n != p_Frame.parts.size()) return 0;
    float s_Worst = 0;
    for (size_t i = 0; i < n; ++i) {
        const Part& t = p_Frame.parts[i];
        const Part s_Now = At<Part>(p[i], 0x80);
        s_Worst = std::max(s_Worst, std::hypot(t.pos[0] - s_Now.pos[0], t.pos[1] - s_Now.pos[1], t.pos[2] - s_Now.pos[2]));
#ifdef __APPLE__
        using SetTransform_t = void (*)(void*, mac::Transform);
        mac::Transform s_To;
        static_assert(sizeof(s_To) == sizeof(t));
        std::memcpy(&s_To, &t, sizeof(t));
        (*reinterpret_cast<SetTransform_t* const*>(p[i]))[9](p[i], s_To);
#else
        using SetTransform_t = void (*)(void*, const Part*);
        (*reinterpret_cast<SetTransform_t* const*>(p[i]))[8](p[i], &t);
#endif
    }
    return s_Worst;
}

bool TakeDown(ZActor* p_Actor, EDeathType p_Type, EDeathContext p_Context) {
    // ZActor_KillActor and its knock-out twin only wrap this function, and always say "murder", which makes
    // every witness blame the local player. The call sits at a fixed place inside KillActor.
#ifdef __APPLE__
    using TakeDown_t = void (*)(ZActor*, EDeathType, EDeathContext, TEntityRef<IItem>, ZEntityRef, int, bool, EDamageEvent, EDeathBehavior, bool, bool, bool);
    mac::Engine<TakeDown_t>(kZActor_TakeDown)(p_Actor, p_Type, p_Context, {}, {}, 0, false, EDamageEvent::eDE_UNDEFINED,
        EDeathBehavior::eDB_NO_IMPACT_ANIM, false, false, false);
    return true;
#else
    using TakeDown_t = void (*)(ZActor*, EDeathType, EDeathContext, TEntityRef<IItem>*, void**, int, bool, EDamageEvent, EDeathBehavior, void*, bool, bool);
    static const auto s_Function = []() -> TakeDown_t {
        if (!Functions::ZActor_KillActor->Exists()) return nullptr;
        const auto* s_Call = *reinterpret_cast<const uint8_t* const*>(Functions::ZActor_KillActor) + 0xB2;
        if (*s_Call != 0xE8) return nullptr;
        int32_t s_Offset;
        std::memcpy(&s_Offset, s_Call + 1, 4);
        return reinterpret_cast<TakeDown_t>(const_cast<uint8_t*>(s_Call) + 5 + s_Offset);
    }();
    if (!s_Function) return false;
    TEntityRef<IItem> s_Item;
    void* s_SetPiece = nullptr;
    s_Function(p_Actor, p_Type, p_Context, &s_Item, &s_SetPiece, 0, false, EDamageEvent::eDE_UNDEFINED,
               EDeathBehavior::eDB_NO_IMPACT_ANIM, nullptr, false, false);
    return true;
#endif
}

void Encode(const Frame& p_Frame, std::vector<uint8_t>& p_Out) {
    for (const Part& p : p_Frame.parts) {
        WirePart w;
        std::memcpy(w.pos, p.pos, 12);
        for (int k = 0; k < 4; ++k) w.rot[k] = static_cast<int16_t>(std::lround(std::clamp(p.rot[k], -1.f, 1.f) * 32767.f));
        const auto* b = reinterpret_cast<const uint8_t*>(&w);
        p_Out.insert(p_Out.end(), b, b + sizeof(w));
    }
}

static bool Normalize(float* q) {
    const float n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (!(n > 0.1f)) return false;
    for (int k = 0; k < 4; ++k) q[k] /= n;
    return true;
}

bool Decode(const uint8_t* p_Data, size_t p_Parts, Frame& p_Out) {
    p_Out.parts.resize(p_Parts);
    for (size_t i = 0; i < p_Parts; ++i) {
        WirePart w;
        std::memcpy(&w, p_Data + i * sizeof(w), sizeof(w));
        Part& p = p_Out.parts[i];
        for (int k = 0; k < 4; ++k) p.rot[k] = w.rot[k] / 32767.f;
        std::memcpy(p.pos, w.pos, 12);
        p.pos[3] = 1.f;
        if (!Normalize(p.rot) || !(std::fabs(p.pos[0]) + std::fabs(p.pos[1]) + std::fabs(p.pos[2]) < 1e5f)) return false;
    }
    return p_Parts != 0;
}

void Sample(const std::vector<Frame>& p_Frames, double p_Time, Frame& p_Out) {
    size_t i = 0;
    while (i + 1 < p_Frames.size() && p_Frames[i + 1].time <= p_Time) ++i;
    p_Out = p_Frames[i];
    if (i + 1 >= p_Frames.size() || p_Time <= p_Frames[i].time) return;
    const Frame& b = p_Frames[i + 1];
    if (b.parts.size() != p_Out.parts.size()) return;
    const auto t = static_cast<float>((p_Time - p_Out.time) / (b.time - p_Out.time));
    for (size_t k = 0; k < b.parts.size(); ++k) {
        Part& p = p_Out.parts[k];
        const Part& q = b.parts[k];
        const float d = p.rot[0] * q.rot[0] + p.rot[1] * q.rot[1] + p.rot[2] * q.rot[2] + p.rot[3] * q.rot[3];
        for (int c = 0; c < 4; ++c) {
            p.rot[c] += ((d < 0 ? -q.rot[c] : q.rot[c]) - p.rot[c]) * t;
            p.pos[c] += (q.pos[c] - p.pos[c]) * t;
        }
        Normalize(p.rot);
    }
}

} // namespace ragdoll
