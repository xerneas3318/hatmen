#pragma once

// Captures and overrides characters' final skeleton poses.
//
// Every character (47 and all NPCs) is animated by a ZHM5Animator, whose
// IBoneAnimator::UpdateBones (vtable slot 1) writes the finished pose, after IK and ragdoll
// blending, as an array of 32-byte bones. Rotations are relative to the parent bone, so a pose
// can be moved between bodies. We swap that vtable slot and, once the original ran, copy the
// pose out ("capture") or replace the body bones ("puppet"). Bones are matched by name, because
// bone order differs between skeletons. UpdateBones may run on worker threads, so state is locked.

#include <array>
#include <cstdint>
#include <memory>
#include <string>

class ZHM5BaseCharacter;

namespace pose {

inline constexpr const char* kBodyBones[] = {
#include "BodyBones.inc"
};
inline constexpr size_t kBoneCount = std::size(kBodyBones);

struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
};

struct Pose {
    std::array<Quat, kBoneCount> rot;
    float pelvis[3] {}; // pelvis offset from the character origin (crouching, climbing, ...)
};

// Wire format: smallest-three quaternions in 48 bits, pelvis in 1/4096 m.
#pragma pack(push, 1)
struct WirePose {
    int16_t pelvis[3];
    uint16_t rot[kBoneCount][3];
};
#pragma pack(pop)

void Encode(const Pose& p_In, WirePose& p_Out);
void Decode(const WirePose& p_In, Pose& p_Out);
void Blend(const Pose& a, const Pose& b, float t, Pose& p_Out);

using Key = const void*; // a character's outer IBoneAnimator

Key KeyOf(ZHM5BaseCharacter* p_Character); // nullptr if unavailable
size_t MatchingBones(Key p_Key);           // how many body bones this skeleton has

bool Install(ZHM5BaseCharacter* p_Character, std::string& p_Info);
void Uninstall();

void Capture(Key p_Key, bool p_Enabled);
bool GetCaptured(Key p_Key, Pose& p_Out);
void SetPuppet(Key p_Key, std::shared_ptr<const Pose> p_Pose);
void ClearPuppet(Key p_Key);
void ClearAll();
uint64_t AppliedCount();

} // namespace pose
