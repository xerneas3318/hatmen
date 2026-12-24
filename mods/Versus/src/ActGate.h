#pragma once

// Stops the engine from running an NPC's own actions while something else controls it.
//
// The game's per-NPC "perform current act" function (0x1403b6bb0 in 3.300.1) is called once per
// frame for every active NPC on the main thread. It already returns early for NPCs in certain
// states, so skipping it is a situation the engine expects. Without this, a remotely controlled
// NPC still reacts to sounds and fights; the stand-in even crashes the game, because 47's outfit
// has no NPC reaction animations.

#include <cstdint>
#include <string>

class ZActor;

namespace actgate {

bool Install(std::string& p_Info); // call from the main thread
void Uninstall();
void Hold(ZActor* p_Actor, bool p_Hold);
void Clear();
uint64_t SkippedCount();

} // namespace actgate
