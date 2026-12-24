#pragma once

// Reading and placing ragdolls: the bodies of dead and unconscious NPCs.
//
// character +0x68 -> ragdoll handler +0xA8 -> ZPhysicsSystemEntity (active flag at +0x30) +0x68 ->
// ZPhysicsSystem, whose array at +8 holds one ZPhysicsObject per body part. The same NPC has the same
// parts in the same order in every copy of the game, so copying all parts copies the body exactly.
// ZPhysicsObject's vtable slot 8 teleports a part and takes the physics lock itself.
// Verified against HITMAN 3.300.1.

#include <cstdint>
#include <vector>

#include <Glacier/Enums.h>

class ZActor;

namespace ragdoll {

struct alignas(16) Part {
    float rot[4]; // quaternion
    float pos[4];
};

struct Frame {
    double time = 0;
    std::vector<Part> parts;
};

#pragma pack(push, 1)
struct WirePart {
    float pos[3];
    int16_t rot[4];
};
#pragma pack(pop)

bool IsActive(ZActor* p_Actor); // false once it has come to rest
bool Read(ZActor* p_Actor, Frame& p_Out);
float Apply(ZActor* p_Actor, const Frame& p_Frame); // returns how far off the body was
// Kill or knock out. eDC_MURDER blames the local player; eDC_NOT_HERO is for what the other player did.
bool TakeDown(ZActor* p_Actor, EDeathType p_Type, EDeathContext p_Context);

void Encode(const Frame& p_Frame, std::vector<uint8_t>& p_Out);
bool Decode(const uint8_t* p_Data, size_t p_Parts, Frame& p_Out);
void Sample(const std::vector<Frame>& p_Frames, double p_Time, Frame& p_Out);

} // namespace ragdoll
