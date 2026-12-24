#pragma once

// Levels offered in the Versus menu. These six are HITMAN World of Assassination Part One, which
// every edition includes. The files of the other levels are on every player's disk too, so before
// adding any, the mod has to check that each player in the match actually owns them.

#include <cstring>

namespace versus {

struct Map {
    const char* key; // sent over the network
    const char* name;
    const char* scene;
};

inline constexpr Map kMaps[] = {
    { "paris", "Paris - The Showstopper", "assembly:/_PRO/Scenes/Missions/Paris/_Scene_FashionShowHit_01.entity" },
    { "sapienza", "Sapienza - World of Tomorrow", "assembly:/_PRO/Scenes/Missions/CoastalTown/Mission01.entity" },
    { "marrakesh", "Marrakesh - A Gilded Cage", "assembly:/_PRO/Scenes/Missions/Marrakesh/_Scene_Mission_Spider.entity" },
    { "bangkok", "Bangkok - Club 27", "assembly:/_PRO/Scenes/Missions/Bangkok/_Scene_Mission_Tiger.entity" },
    { "colorado", "Colorado - Freedom Fighters", "assembly:/_PRO/Scenes/Missions/Colorado_2/_scene_mission_bull.entity" },
    { "hokkaido", "Hokkaido - Situs Inversus", "assembly:/_PRO/Scenes/Missions/Hokkaido/_Scene_Mission_SnowCrane.entity" },
};

inline const Map* FindMap(const char* p_Key) {
    for (const Map& m : kMaps)
        if (std::strcmp(m.key, p_Key) == 0) return &m;
    return nullptr;
}

} // namespace versus
