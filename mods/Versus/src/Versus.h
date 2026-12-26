#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "IPluginInterface.h"
#include "Glacier/ZEntity.h"
#include "Glacier/ZActor.h"

#include <Glacier/ZItem.h>
#include <Glacier/ZPrimitives.h>

#include "Net.h"
#include "NpcSync.h"
#include "Snapshots.h"
#include "Starts.h"

struct SGameUpdateEvent;
class ZGlobalOutfitKit;

class Versus : public IPluginInterface {
public:
    ~Versus() override;

    void Init() override;
    void OnEngineInitialized() override;
    void OnDrawUI(bool p_HasFocus) override;
    void OnDrawMenu() override;
    void OnDraw3D(IRenderer* p_Renderer) override;

private:
    struct Peer {
        std::string m_Name;
        versus::ItemId m_Item {};
        versus::PlayerState m_State {};
        bool m_HasState = false;
        bool m_Alive = true;
    };

    void OnFrameUpdate(const SGameUpdateEvent& p_UpdateEvent);
    void Reapply(int p_Slot);
    void OnLateUpdate(const SGameUpdateEvent& p_UpdateEvent);
    void OnEarlyUpdate(const SGameUpdateEvent& p_UpdateEvent);
    void OnAlwaysUpdate(const SGameUpdateEvent& p_UpdateEvent);
    static double Now();

    // The hold: showing a takedown to its victim.
    void SendHold();
    void ApplyHold();
    void Scatter();
    void MovePlayer(const SMatrix& p_To); // with his camera, which otherwise gets stuck behind walls
    void WatchCamera();
    void WatchStart(); // some levels start 47 seated and pull him back

    // Items (Items.cpp).
    static const TArray<TEntityRef<IItemBase>>& WorldItems();
    void GiveLoadout();
    ZRepositoryID HeldItem();
    void ShowHeldItem(const ZRepositoryID& p_Id); // in the stand-in's hand
    void RemoveShownItem();
    void OnShownItemReady(uint32_t p_Ticket, TEntityRef<IItemBase> p_Item);
    void ReleaseFromHold();

    // Matches and the menu (Menu.cpp).
    void LoadMenuSettings();
    void Connect();
    void HostHere();
    void LeaveMatch();
    void LoadLevel(const std::string& p_Map, const versus::Start* p_Start);
    bool InMatch();
    bool IsMatchLevel();
    bool IsSceneRunning() const;
    bool IsLive() const { return m_LiveAt > 0 && Now() >= m_LiveAt; }
    void SetMenuOpen(bool p_Open);
    void DrawMenuWindow();
    void DrawStatus();
    void DrawBanner();
    void Do(std::function<void()> p_Action); // run on the game thread

    void HandleMessage(const versus::InMsg& p_Msg);
    void HandleHotkeys();
    void RunDebugCommands();
    bool IsInScene() const;
    void ResetRound();

    Peer* CurrentPeer();
    bool AcquireProxy();
    void ApplyPeerToProxy(const Peer& p_Peer);
    void ApplyOutfitToProxy(const versus::PlayerState& p_State);
    void CheckProxyEliminated();
    void KillLocalPlayer();
    void DebugKillProxy();
    void DebugDisguise();
    void DebugKillNpc();
    void DropProxy();
    void AdoptProxy(const TEntityRef<ZActor>& p_Actor, const std::string& p_Why);
    void FillLocalState(versus::PlayerState& p_State);

    void Log(const std::string& p_Line);

    DECLARE_PLUGIN_DETOUR(Versus, void, OnClearScene, ZEntitySceneContext* th, bool p_FullyUnloadScene);

    versus::NetClient m_Net;
    bool m_FrameUpdateRegistered = false;
    bool m_Debug = true;
    std::mutex m_MarkerMutex; // debug marker on the stand-in, drawn by another thread
    SMatrix m_Marker;
    bool m_MarkerShown = false;

    // Match state.
    uint32_t m_MyId = 0;
    std::unordered_map<uint32_t, Peer> m_Peers;
    uint32_t m_PeerId = 0;
    bool m_InScene = false;
    bool m_LocalDead = false;
    bool m_KillSent = false;
    bool m_ProxyKilledBySync = false;
    std::string m_Banner;
    std::chrono::steady_clock::time_point m_BannerUntil {};
    std::chrono::steady_clock::time_point m_LastStateSent {};

    // The NPC standing in for the other player.
    TEntityRef<ZActor> m_Proxy;
    uint64_t m_StandinId = 0;
    bool m_ProxyDriven = false; // m_ProxyMatrix is this frame's position
    SMatrix m_ProxyMatrix;
    versus::SnapshotBuffer m_PeerBuffer;
    versus::RemoteClock m_PeerClock;
    double m_PeerInSceneSince = -1;
    versus::NpcSync m_NpcSync;
    float m_Stray[2][3] {}; // early/late re-apply: npc mean, npc max, stand-in
    std::chrono::steady_clock::time_point m_ProxyOffSince {};
    std::unordered_set<ZActor*> m_RejectedProxies;

    double m_GrappleSince = 0;
    bool m_Grappling = false;      // 47 has hold of the stand-in: the local game animates it
    bool m_ProxyRedressed = false; // wearing the other player's look
    uint8_t m_AppliedOutfit[16] {};
    int32_t m_AppliedCharset = -1;
    int32_t m_AppliedVariation = -1;

    // Hotkey edge detection.
    bool m_F7Down = false;
    bool m_F8Down = false;
    bool m_F9Down = false;
    bool m_F6Down = false;

    // Shared between the game thread (network) and the render thread (menu).
    struct Lobby {
        std::vector<versus::RoomInfo> rooms;
        versus::RoomState room;
    };
    std::mutex m_LobbyMutex;
    Lobby m_Lobby;
    std::vector<std::function<void()>> m_Actions;

    // Menu.
    bool m_MenuOpen = false;
    bool m_MenuKeyDown = false;
    char m_NameInput[33] {};
    char m_AddressInput[65] {};
    int m_MapChoice = 0;
    uint16_t m_Port = 7777;
    std::atomic<bool> m_Hosting = false;
    std::atomic<bool> m_HostFailed = false;
    std::string m_AutoMap; // [debug] auto = <map>: open a match on it, or join one that is open

    // Round.
    SMatrix m_StartFrom {};
    std::vector<SMatrix> m_StartSpots; // still to try, best last
    double m_StartSettled = 0.0, m_StartRetry = 0.0;
    bool m_StartPending = false, m_StartNear = false;
    double m_MovedAt = 0.0, m_CameraNearSince = 0.0;
    ZRepositoryID m_ShownId {};
    uint32_t m_ShownTicket = 0;
    TEntityRef<IItem> m_ShownItem;

    std::string m_LoadMap;
    const versus::Start* m_LoadStart = nullptr; // where to start there; nullptr = the usual place
    bool m_Scattered = false; // starting points were handed out in this level
    std::atomic<double> m_LiveAt = -1; // when eliminations start to count
    double m_LastHoldSent = -1;
    std::atomic<double> m_HeldUntil = -1;
    bool m_HeldApplied = false;
    SMatrix m_HeldMatrix;
    versus::SnapshotBuffer m_HeldBuffer;
    versus::RemoteClock m_HeldClock;

    bool m_PoseHooked = false;
    std::string m_PoseInfo;
};

DECLARE_ZHM_PLUGIN(Versus)
