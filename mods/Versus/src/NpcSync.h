#pragma once

// Keeps the level's NPCs the same in both players' games.
//
// Each NPC is simulated by the player closest to it (ties go to the lower player id), so its AI reacts natively
// to that player; the other game shows it as a puppet: position, heading and, when near enough to
// matter, the full skeleton pose. NPCs are matched by entity id, which is identical in every copy
// of the level. An NPC that is reacting to a player (searching, arresting, shooting, fleeing) belongs
// to that player, however close the other one is. Deaths, knock-outs and waking up are sent as
// reliable events by whoever caused them. A body belongs to whoever caused it or last dragged it;
// while it moves, all of its ragdoll's parts are streamed (see Ragdoll.h).

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "Glacier/ZActor.h"
#include "Glacier/ZEntity.h"
#include "Glacier/ZSpatialEntity.h"

#include "Net.h"
#include "Pose.h"
#include "Ragdoll.h"
#include "Snapshots.h"

namespace versus {

uint64_t ActorId(ZActor* p_Actor);

class NpcSync {
public:
    struct Stats {
        int mine = 0, puppets = 0, posed = 0;
        float maxError = 0, meanError = 0; // puppets: distance to where the owner has them
        size_t bytesPerFrame = 0;
        int claimed = 0, bodiesSent = 0, bodiesShown = 0;
        float bodyError = 0; // shown bodies: worst distance to where the owner has them
    };

    std::function<void(const std::string&)> log;

    void Reset();
    void Release(); // opponent gone: hand every NPC back to the local AI
    void OnNpcs(const std::vector<uint8_t>& p_Data, double p_Now);
    void OnNpcDown(const std::vector<uint8_t>& p_Data);
    void OnBodies(const std::vector<uint8_t>& p_Data, double p_Now);
    void Update(double p_Now, const float* p_Me, const float* p_Peer, uint64_t p_SkipA, uint64_t p_SkipB, bool p_LowerId, NetClient& p_Net);

    // Puts driven NPCs back where Update() placed them; returns {mean, max} distance they had strayed.
    std::pair<float, float> Reapply();

    TEntityRef<ZActor> Find(uint64_t p_Id);
    Stats GetStats() const { return m_Stats; }

private:
    enum Life : uint8_t { Alive = 0, Dead = 1, Pacified = 2, Off = 3 };
    struct Npc {
        TEntityRef<ZActor> ref;
        pose::Key key = nullptr;
        Life life = Alive;
        bool mine = true;
        bool seen = false;      // life has been sampled at least once
        uint8_t remoteDown = 0; // downed by the other player
        bool puppet = false;    // pose currently overridden
        bool captured = false;
        double lastReceived = -1e9;
        size_t index = 0;             // in the actor list
        double reactingUntil = -1e9;  // to us
        double peerClaim = -1e9;      // last time the other player said it is reacting to them
        bool bodyMine = false;        // we decide where this body is
        bool bodyHidden = false;
        bool bodyAway = false;        // hidden by the other player
        ragdoll::Frame away;          // where we keep it then
        double lastActivate = -1e9, lastBody = -1e9;
        std::vector<ragdoll::Frame> body; // newest two or three
        SnapshotBuffer buffer;
    };

    void Index(double p_Now);
    void PutAway(ZActor* p_Actor, Npc& p_Npc, double p_Now);
    void SyncBody(uint64_t p_Id, Npc& p_Npc, double p_Now, double p_Play, NetClient& p_Net);
    void Unpuppet(Npc& p_Npc);
    static Life LifeOf(ZActor* p_Actor);

    std::unordered_map<uint64_t, Npc> m_Npcs;
    RemoteClock m_Clock;
    double m_LastIndex = -1e9, m_LastSend = -1e9;
    double m_LastBodySend = -1e9;
    std::vector<uint8_t> m_BodyOut;
    size_t m_RoundRobin = 0;
    Stats m_Stats;

    struct Drive { ZSpatialEntity* spatial; SMatrix matrix; };
    std::vector<Drive> m_Drives; // rebuilt every frame
};

} // namespace versus
