#include "NpcSync.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "ActGate.h"
#include "Functions.h"
#include "Globals.h"

#include <Glacier/ZBehavior.h>

#include <Glacier/ZSpatialEntity.h>

namespace versus {
namespace {

constexpr double kSendInterval = 1.0 / 15.0;
constexpr double kPlaybackDelay = 0.15;    // two send intervals, so there is always a next snapshot
constexpr double kStale = 1.5;             // no update for this long: back to local AI
constexpr size_t kMaxPosed = 40;           // NPCs per frame sent with a full pose
constexpr size_t kMaxPlain = 40;           // others per frame (position only, round robin)
constexpr float kPoseRange = 45.f;         // metres from the viewer
constexpr float kTie = 1.5f;                // metres; see Update()
constexpr float kPlainCorrection = 1.5f;   // unposed NPCs walk on their own until this far off

float Distance(const float* a, const float* b) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

ZSpatialEntity* Spatial(const TEntityRef<ZActor>& p_Ref) {
    return p_Ref ? p_Ref.m_entityRef.QueryInterface<ZSpatialEntity>() : nullptr;
}

// Is this behaviour a reaction to something a player did, rather than daily routine?
bool IsReaction(ECompiledBehaviorType p_Type) {
    const int t = static_cast<int>(p_Type);
    return t == 45 || t == 46             // (limited) search
        || t == 60 || t == 65 || t == 72  // alerted, investigating a weapon, cautious search
        || (t >= 75 && t <= 77)           // dead body
        || (t >= 80 && t <= 107)          // arrest, aiming, combat, combat movement and search
        || t == 114 || t == 118           // aim reaction, fleeing
        || t == 165;                      // witnessed an attack
}

template <typename T>
void Append(std::vector<uint8_t>& p_Out, const T& p_Value) {
    const auto* b = reinterpret_cast<const uint8_t*>(&p_Value);
    p_Out.insert(p_Out.end(), b, b + sizeof(T));
}

} // namespace

uint64_t ActorId(ZActor* p_Actor) {
    if (!p_Actor) return 0;
    ZEntityRef s_Ref;
    p_Actor->GetID(s_Ref);
    return s_Ref ? s_Ref->GetType()->m_nEntityID : 0;
}

NpcSync::Life NpcSync::LifeOf(ZActor* p_Actor) {
    if (p_Actor->IsPacified()) return Pacified; // first: IsDead() is true for the unconscious as well
    if (p_Actor->IsDead()) return Dead;
    return p_Actor->IsAlive() ? Alive : Off;
}

void NpcSync::Reset() {
    m_Drives.clear();
    m_Npcs.clear();
    m_Clock.Reset();
    m_LastIndex = m_LastSend = -1e9;
    m_Stats = {};
}

void NpcSync::Unpuppet(Npc& p_Npc) {
    if (p_Npc.puppet) {
        pose::ClearPuppet(p_Npc.key);
        actgate::Hold(p_Npc.ref.m_pInterfaceRef, false);
    }
    p_Npc.puppet = false;
}

void NpcSync::Release() {
    m_Drives.clear();
    for (auto& [id, n] : m_Npcs) {
        Unpuppet(n);
        if (n.captured) pose::Capture(n.key, false);
        n.captured = false;
        n.mine = true;
        n.body.clear();
        n.peerClaim = -1e9;
        n.buffer.Clear();
        n.lastReceived = -1e9;
    }
    m_Clock.Reset();
    m_Stats = {};
}

std::pair<float, float> NpcSync::Reapply() {
    float s_Sum = 0, s_Max = 0;
    for (const auto& d : m_Drives) {
        const SMatrix m = d.spatial->GetObjectToWorldMatrix();
        const float a[3] = { m.Trans.x, m.Trans.y, m.Trans.z }, b[3] = { d.matrix.Trans.x, d.matrix.Trans.y, d.matrix.Trans.z };
        const float e = Distance(a, b);
        s_Sum += e;
        s_Max = std::max(s_Max, e);
        d.spatial->SetObjectToWorldMatrixFromEditor(d.matrix);
    }
    return { m_Drives.empty() ? 0.f : s_Sum / static_cast<float>(m_Drives.size()), s_Max };
}

void NpcSync::Index(double p_Now) {
    if (p_Now - m_LastIndex < 2.0) return;
    m_LastIndex = p_Now;
    auto* s_Manager = Globals::ActorManager;
    for (size_t i = 0; s_Manager && i < s_Manager->m_activatedActors.size(); ++i) {
        const auto& s_Ref = s_Manager->m_activatedActors[i];
        const uint64_t s_Id = ActorId(s_Ref.m_pInterfaceRef);
        if (!s_Id) continue;
        Npc& n = m_Npcs[s_Id];
        n.ref = s_Ref;
        n.index = i;
        n.key = pose::KeyOf(s_Ref.m_pInterfaceRef);
    }
}

TEntityRef<ZActor> NpcSync::Find(uint64_t p_Id) {
    const auto it = m_Npcs.find(p_Id);
    return it == m_Npcs.end() ? TEntityRef<ZActor> {} : it->second.ref;
}

void NpcSync::OnNpcs(const std::vector<uint8_t>& p_Data, double p_Now) {
    if (p_Data.size() < 6) return;
    uint32_t s_Time;
    uint16_t s_Count;
    std::memcpy(&s_Time, p_Data.data(), 4);
    std::memcpy(&s_Count, p_Data.data() + 4, 2);
    m_Clock.Observe(s_Time / 1000.0, p_Now);

    size_t o = 6;
    for (uint16_t i = 0; i < s_Count; ++i) {
        if (o + sizeof(NpcEntry) > p_Data.size()) return;
        NpcEntry e;
        std::memcpy(&e, p_Data.data() + o, sizeof(e));
        o += sizeof(e);
        Snapshot s;
        s.time = s_Time / 1000.0;
        const float cs = std::cos(e.heading), sn = std::sin(e.heading);
        const float m[16] = { cs, sn, 0, 0, -sn, cs, 0, 0, 0, 0, 1, 0, e.pos[0], e.pos[1], e.pos[2], 1 };
        std::memcpy(s.matrix, m, sizeof(m));
        if (e.flags & 1) {
            if (o + sizeof(pose::WirePose) > p_Data.size()) return;
            pose::WirePose w;
            std::memcpy(&w, p_Data.data() + o, sizeof(w));
            o += sizeof(w);
            pose::Decode(w, s.pose);
            s.hasPose = true;
        }
        if (!std::isfinite(e.pos[0] + e.pos[1] + e.pos[2] + e.heading)) continue;
        const auto it = m_Npcs.find(e.id);
        if (it == m_Npcs.end()) continue;
        // Don't blend across a gap or between posed and unposed stretches.
        if (p_Now - it->second.lastReceived > kStale) it->second.buffer.Clear();
        it->second.buffer.Push(std::move(s));
        it->second.lastReceived = p_Now;
        if (e.flags & 2) it->second.peerClaim = p_Now;
    }
}

void NpcSync::OnNpcDown(const std::vector<uint8_t>& p_Data) {
    if (p_Data.size() < sizeof(NpcDown)) return;
    NpcDown d;
    std::memcpy(&d, p_Data.data(), sizeof(d));
    const auto it = m_Npcs.find(d.id);
    if (it == m_Npcs.end() || !it->second.ref) return;
    Npc& n = it->second;
    n.remoteDown = d.kind;
    ZActor* s_Actor = n.ref.m_pInterfaceRef;
    static const char* s_Kinds[] = { "woken up", "killed", "knocked out", "hidden" };
    if (log && d.kind < 4) log("npc '" + std::string(s_Actor->m_sActorName.c_str()) + "' " + s_Kinds[d.kind] + " by the other player");
    if (d.kind == 0) {
        n.body.clear();
        if (LifeOf(s_Actor) == Pacified) Functions::ZActor_ReviveActor->Call(s_Actor);
        return;
    }
    if (d.kind == 3) {
        n.remoteDown = static_cast<uint8_t>(LifeOf(s_Actor));
        n.body.clear();
        n.bodyHidden = true;
        n.bodyAway = LifeOf(s_Actor) != Alive; // it is in a container over there
        if (n.bodyAway) s_Actor->m_bBodyHidden = true;
        return;
    }
    n.bodyMine = false;
    if (d.kind == 2 && LifeOf(s_Actor) == Alive) {
        Unpuppet(n);
        m_Drives.clear();
        if (!ragdoll::TakeDown(s_Actor, EDeathType::eDT_PACIFY, EDeathContext::eDC_NOT_HERO) && log) log("knock-out function not found");
    }
    if (d.kind == 1 && LifeOf(s_Actor) != Dead) {
        // The body is about to become a ragdoll: nothing may drive it from here on.
        Unpuppet(n);
        m_Drives.clear();
        if (!ragdoll::TakeDown(s_Actor, EDeathType::eDT_KILL, EDeathContext::eDC_NOT_HERO) && log) log("take-down function not found");
    }
}

// [u32 time][u8 count] then per body: u64 id, u8 parts, parts * ragdoll::WirePart
void NpcSync::OnBodies(const std::vector<uint8_t>& p_Data, double p_Now) {
    if (p_Data.size() < 5) return;
    uint32_t s_Time;
    std::memcpy(&s_Time, p_Data.data(), 4);
    m_Clock.Observe(s_Time / 1000.0, p_Now);
    size_t o = 5;
    for (int i = p_Data[4]; i > 0 && o + 9 <= p_Data.size(); --i) {
        uint64_t s_Id;
        std::memcpy(&s_Id, p_Data.data() + o, 8);
        const size_t s_Parts = p_Data[o + 8], s_Size = s_Parts * sizeof(ragdoll::WirePart);
        o += 9;
        if (o + s_Size > p_Data.size()) return;
        ragdoll::Frame f;
        f.time = s_Time / 1000.0;
        const bool s_Good = ragdoll::Decode(p_Data.data() + o, s_Parts, f);
        o += s_Size;
        const auto it = m_Npcs.find(s_Id);
        if (!s_Good || it == m_Npcs.end()) continue;
        Npc& n = it->second;
        n.bodyMine = false; // they are the one moving it now
        if (p_Now - n.lastBody > 1.0) n.body.clear();
        n.lastBody = p_Now;
        n.body.push_back(std::move(f));
        if (n.body.size() > 8) n.body.erase(n.body.begin());
    }
}

// The other player put this body into a container. Switching the NPC off leaves its ragdoll lying there, so keep it
// far below the level instead.
void NpcSync::PutAway(ZActor* a, Npc& n, double p_Now) {
    if (!ragdoll::IsActive(a)) {
        if (p_Now - n.lastActivate > 1.0) {
            n.lastActivate = p_Now;
            Functions::ZHM5BaseCharacter_ActivateRagdoll->Call(a, false);
        }
        return;
    }
    if (n.away.parts.empty()) {
        if (!ragdoll::Read(a, n.away)) return;
        for (auto& s_Part : n.away.parts) s_Part.pos[2] -= 100.f;
    }
    ragdoll::Apply(a, n.away);
}

void NpcSync::SyncBody(uint64_t p_Id, Npc& n, double p_Now, double p_Play, NetClient& p_Net) {
    ZActor* a = n.ref.m_pInterfaceRef;
    if (n.bodyAway) return PutAway(a, n, p_Now);
    if (n.bodyHidden) return;
    if (a->m_bIsBeingDragged || a->m_bIsBeingDumped) { // by us: from now on it is ours
        n.bodyMine = true;
        n.body.clear();
    }
    if (a->m_bBodyHidden) {
        n.bodyHidden = true;
        if (n.bodyMine) p_Net.SendNpcDown({ p_Id, 3 });
        return;
    }
    if (n.bodyMine) {
        ragdoll::Frame f;
        if (m_BodyOut.empty() || m_BodyOut[4] >= 8 || !ragdoll::Read(a, f)) return; // not moving any more
        Append(m_BodyOut, p_Id);
        m_BodyOut.push_back(static_cast<uint8_t>(f.parts.size()));
        ragdoll::Encode(f, m_BodyOut);
        ++m_BodyOut[4];
        ++m_Stats.bodiesSent;
        return;
    }
    if (n.body.empty()) return;
    if (!ragdoll::IsActive(a)) {
        // At rest here, but the other player is moving it.
        if (p_Now - n.lastActivate > 1.0) {
            n.lastActivate = p_Now;
            Functions::ZHM5BaseCharacter_ActivateRagdoll->Call(a, false);
        }
        return;
    }
    while (n.body.size() > 2 && n.body[1].time <= p_Play) n.body.erase(n.body.begin());
    ragdoll::Frame f;
    ragdoll::Sample(n.body, p_Play, f);
    m_Stats.bodyError = std::max(m_Stats.bodyError, ragdoll::Apply(a, f));
    ++m_Stats.bodiesShown;
    if (p_Now - n.lastBody > 0.5 && p_Play > n.body.back().time) n.body.clear(); // came to rest over there: leave it to physics
}

void NpcSync::Update(double p_Now, const float* p_Me, const float* p_Peer, uint64_t p_SkipA, uint64_t p_SkipB, bool p_LowerId, NetClient& p_Net) {
    Index(p_Now);
    m_Drives.clear();
    const bool s_Send = p_Now - m_LastSend >= kSendInterval;
    const double s_Play = m_Clock.Valid() ? m_Clock.ToRemote(p_Now) - kPlaybackDelay : 0;

    struct Out { uint64_t id; Npc* npc; SMatrix matrix; float view; };
    std::vector<Out> s_Out;
    Stats s_Stats;
    s_Stats.bytesPerFrame = m_Stats.bytesPerFrame;
    int s_Measured = 0;
    m_Stats.claimed = m_Stats.bodiesSent = m_Stats.bodiesShown = 0;
    m_Stats.bodyError = 0;
    m_BodyOut.clear();
    if (p_Now - m_LastBodySend >= 1.0 / 30.0) {
        m_LastBodySend = p_Now;
        Append(m_BodyOut, static_cast<uint32_t>(p_Now * 1000.0));
        m_BodyOut.push_back(0);
    }

    for (auto& [id, n] : m_Npcs) {
        ZActor* a = n.ref.m_pInterfaceRef;
        ZSpatialEntity* s_Spatial = Spatial(n.ref);
        if (!a || !s_Spatial) continue;
        if (id == p_SkipA || id == p_SkipB) { // the stand-ins are players, not NPCs
            if (id != p_SkipA) Unpuppet(n); // (our own stand-in is driven by Versus)
            n.puppet = false;
            n.seen = false;
            continue;
        }

        const Life s_Life = LifeOf(a);
        if (n.seen && s_Life != n.life && (s_Life == Dead || s_Life == Pacified) && n.remoteDown != s_Life) {
            p_Net.SendNpcDown({ id, static_cast<uint8_t>(s_Life) });
            if (log) log("npc '" + std::string(a->m_sActorName.c_str()) + "' " + (s_Life == Dead ? "killed" : "knocked out") + " here, telling the other player");
            if (n.life == Alive) n.bodyMine = true;
        }
        if (n.seen && n.life == Pacified && s_Life == Alive) {
            if (n.bodyMine) p_Net.SendNpcDown({ id, 0 });
            n.remoteDown = 0;
            n.body.clear();
        }
        n.life = s_Life;
        n.seen = true;
        // Bodies are moved by physics (moving the character itself crashes the game), and
        // switched-off NPCs ignore us.
        if (s_Life != Alive) {
            Unpuppet(n);
            if (n.captured) { pose::Capture(n.key, false); n.captured = false; }
            if (s_Life != Off) SyncBody(id, n, p_Now, s_Play, p_Net);
            continue;
        }

        const SMatrix m = s_Spatial->GetObjectToWorldMatrix();
        const float s_Pos[3] = { m.Trans.x, m.Trans.y, m.Trans.z };
        const float s_ToMe = Distance(s_Pos, p_Me), s_ToPeer = Distance(s_Pos, p_Peer);
        // The closer player runs the NPC. Both games evaluate the same rule from opposite sides, so
        // when it is a close call the player with the lower id gets it, and never both or neither.
        n.mine = p_LowerId ? s_ToMe - s_ToPeer < kTie : s_ToPeer - s_ToMe >= kTie;
        // Reactions first: its AI only knows what it is doing in the game of the player it reacts to.
        if (Globals::BehaviorService && n.index < 500)
            if (const auto* b = Globals::BehaviorService->m_aBehaviorStates[n.index].m_pCurrentBehavior; b && IsReaction(b->eBehaviorType))
                n.reactingUntil = p_Now + 2.0;
        const bool s_Mine = n.reactingUntil > p_Now, s_Theirs = p_Now - n.peerClaim < 0.7;
        if (s_Mine != s_Theirs) n.mine = s_Mine;
        if (s_Mine && n.mine) ++m_Stats.claimed;
        if (n.remoteDown == Pacified) n.mine = false; // unconscious only on their side

        if (n.mine) {
            Unpuppet(n);
            n.buffer.Clear();
            n.lastReceived = -1e9;
            ++s_Stats.mine;
            if (s_Send) s_Out.push_back({ id, &n, m, s_ToPeer });
            continue;
        }

        if (n.captured) { pose::Capture(n.key, false); n.captured = false; }
        Snapshot s;
        if (p_Now - n.lastReceived > kStale || !n.buffer.Sample(s_Play, s)) { Unpuppet(n); continue; }

        ++s_Stats.puppets;
        const float s_Error = Distance(s_Pos, s.matrix + 12);
        if (s.hasPose && n.key) {
            SMatrix t;
            std::memcpy(&t, s.matrix, sizeof(t));
            s_Spatial->SetObjectToWorldMatrixFromEditor(t);
            m_Drives.push_back({ s_Spatial, t });
            pose::SetPuppet(n.key, std::make_shared<const pose::Pose>(s.pose));
            if (!n.puppet) actgate::Hold(a, true);
            n.puppet = true;
            ++s_Stats.posed;
            s_Stats.maxError = std::max(s_Stats.maxError, s_Error);
            s_Stats.meanError += s_Error;
            ++s_Measured;
        }
        else {
            Unpuppet(n);
            if (s_Error > kPlainCorrection) {
                SMatrix t;
                std::memcpy(&t, s.matrix, sizeof(t));
                s_Spatial->SetObjectToWorldMatrixFromEditor(t);
            }
        }
    }
    if (s_Measured) s_Stats.meanError /= static_cast<float>(s_Measured);

    if (s_Send) {
        m_LastSend = p_Now;
        std::ranges::sort(s_Out, {}, &Out::view);
        std::vector<uint8_t> s_Data;
        Append(s_Data, static_cast<uint32_t>(p_Now * 1000.0));
        Append(s_Data, uint16_t(0));
        uint16_t s_Count = 0;
        auto s_Add = [&](const Out& o, const pose::Pose* p_Pose) {
            const NpcEntry e { o.id, { o.matrix.Trans.x, o.matrix.Trans.y, o.matrix.Trans.z },
                std::atan2(o.matrix.XAxis.y, o.matrix.XAxis.x), static_cast<uint8_t>((p_Pose ? 1 : 0) | (o.npc->reactingUntil > p_Now ? 2 : 0)) };
            Append(s_Data, e);
            if (p_Pose) {
                pose::WirePose w;
                pose::Encode(*p_Pose, w);
                Append(s_Data, w);
            }
            ++s_Count;
        };

        size_t s_Near = 0;
        while (s_Near < s_Out.size() && s_Near < kMaxPosed && s_Out[s_Near].view < kPoseRange) ++s_Near;
        for (size_t i = 0; i < s_Out.size(); ++i) {
            Npc& n = *s_Out[i].npc;
            const bool s_Want = i < s_Near && n.key;
            if (s_Want != n.captured) { pose::Capture(n.key, s_Want); n.captured = s_Want; }
            pose::Pose s_Pose;
            if (s_Want && pose::GetCaptured(n.key, s_Pose)) s_Add(s_Out[i], &s_Pose);
        }
        const size_t s_Far = s_Out.size() - s_Near;
        for (size_t k = 0; k < std::min(kMaxPlain, s_Far); ++k) s_Add(s_Out[s_Near + (m_RoundRobin + k) % s_Far], nullptr);
        if (s_Far) m_RoundRobin = (m_RoundRobin + kMaxPlain) % s_Far;

        std::memcpy(s_Data.data() + 4, &s_Count, 2);
        if (s_Count) p_Net.SendNpcs(s_Data);
        s_Stats.bytesPerFrame = s_Data.size();
    }
    if (m_BodyOut.size() > 5) p_Net.SendBodies(m_BodyOut);
    s_Stats.claimed = m_Stats.claimed;
    s_Stats.bodiesSent = m_Stats.bodiesSent;
    s_Stats.bodiesShown = m_Stats.bodiesShown;
    s_Stats.bodyError = m_Stats.bodyError;
    m_Stats = s_Stats;
}

} // namespace versus
