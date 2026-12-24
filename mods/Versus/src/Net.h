#pragma once

// Versus wire protocol client (see versus/PROTOCOL.md). All socket I/O runs on a
// background thread; the game thread only calls Send*/Poll, which are thread-safe.

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "Pose.h"

namespace versus {

constexpr uint16_t kProtocolVersion = 3;
constexpr uint8_t kFlagAlive = 1;
constexpr uint8_t kFlagInScene = 2;

#pragma pack(push, 1)
struct PlayerState {
    float matrix[16] {};
    uint8_t outfit[16] {};
    int32_t charset = 0;
    int32_t variation = 0;
    uint8_t flags = 0;
    uint64_t standin = 0; // entity id of the NPC this player uses as the opponent's stand-in
    uint32_t time = 0;    // sender clock, ms
};

struct StateFrame {
    PlayerState state;
    pose::WirePose pose;
};

// One NPC inside an NPCS frame ([u32 time][u16 count] then entries).
struct NpcEntry {
    uint64_t id;
    float pos[3];
    float heading;
    uint8_t flags; // bit0: a WirePose follows; bit1: it is reacting to the sender, who therefore runs it
};

struct NpcDown {
    uint64_t id;
    uint8_t kind; // 0 = woke up, 1 = dead, 2 = unconscious, 3 = body hidden in a container
};

// How an attacker is holding the victim: the victim's own character is shown exactly like this.
struct HeldFrame {
    uint32_t to; // victim (outgoing) / attacker (incoming)
    uint32_t time;
    float matrix[16];
    pose::WirePose pose;
};
#pragma pack(pop)
static_assert(sizeof(PlayerState) == 101 && sizeof(NpcEntry) == 25 && sizeof(NpcDown) == 9);

enum class MsgType : uint8_t {
    Hello = 1,
    Welcome = 2,
    State = 3,
    PeerState = 4,
    Kill = 5,
    Died = 6,
    MatchOver = 7,
    PeerLeft = 8,
    PeerJoined = 9,
    Ready = 10,
    Npcs = 11,
    PeerNpcs = 12,
    NpcDown = 13,
    PeerNpcDown = 14,
    Held = 15,
    PeerHeld = 16,
    Bodies = 17,
    PeerBodies = 18,
    Create = 20,
    Join = 21,
    Leave = 22,
    SetMap = 23,
    Start = 24,
    Rooms = 25,
    Room = 26,
    Load = 27,
    Go = 28,
    // Synthetic, never on the wire: emitted by the client thread.
    Connected = 200,
    Disconnected = 201,
};

using ItemId = std::array<uint8_t, 16>;

struct RoomInfo {
    uint32_t id = 0;
    std::string host, map;
    int players = 0, max = 0;
    bool playing = false;
};

struct RoomState {
    struct Player {
        uint32_t id = 0;
        std::string name;
        bool inLevel = false;
    };
    uint32_t id = 0; // 0 = not in a match
    uint32_t host = 0;
    std::string map;
    bool playing = false;
    std::vector<Player> players;
};

struct InMsg {
    MsgType type;
    uint32_t a = 0; // id / killer / winner / peer
    uint32_t b = 0; // loser
    PlayerState state {};
    bool hasPose = false;
    pose::WirePose pose {};
    std::string name;
    std::vector<uint8_t> data; // raw NPC payload
    ItemId item {};
    std::vector<RoomInfo> rooms;
    RoomState room;
};

class NetClient {
public:
    ~NetClient();

    void Start(const std::string& p_Host, uint16_t p_Port, const std::string& p_Name);
    void Stop();

    // The item is the repository id of what the player has in hand; all zero for nothing.
    void SendState(const PlayerState& p_State, const pose::WirePose* p_Pose, const ItemId& p_Item);
    void SendNpcs(const std::vector<uint8_t>& p_Data);
    void SendBodies(const std::vector<uint8_t>& p_Data);
    void SendNpcDown(const NpcDown& p_Down);
    void SendKill(uint32_t p_Victim);
    void SendReady();
    void SendHeld(const HeldFrame& p_Frame);
    void SendCreate(const std::string& p_Map);
    void SendJoin(uint32_t p_Room);
    void SendLeave();
    void SendSetMap(const std::string& p_Map);
    void SendStart();

    std::vector<InMsg> Poll();
    bool IsConnected() const { return m_Connected; }
    bool IsRunning() const { return m_Running; }
    int Failures() const { return m_Failures; } // failed attempts since the last success

private:
    void Run();
    void Queue(MsgType p_Type, const void* p_Payload, size_t p_Size, bool p_Droppable);
    bool ParseFrame(const uint8_t* p_Body, size_t p_Len);

    std::string m_Host;
    uint16_t m_Port = 0;
    std::string m_Name;

    std::thread m_Thread;
    std::atomic<bool> m_Running = false;
    std::atomic<bool> m_Connected = false;
    std::atomic<int> m_Failures = 0;

    std::mutex m_Mutex;
    std::deque<std::vector<uint8_t>> m_Outgoing;
    std::vector<InMsg> m_Incoming;
};

} // namespace versus
