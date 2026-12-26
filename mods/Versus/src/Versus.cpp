#include "Versus.h"
#include "Trespass.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <random>
#include <cstdio>
#include <fstream>
#include <cstring>
#include <fstream>
#include <mutex>

#include <imgui.h>

#include "CheatProtect.h"
#include "Scan.h"
#include "Pose.h"
#include "ActGate.h"
#include "Host.h"
#ifndef __APPLE__
#include "CrashLog.h"
#endif

#include "Functions.h"
#include "Globals.h"
#include "Hooks.h"
#include "Logging.h"
#include "IRenderer.h"

#include <Glacier/SGameUpdateEvent.h>
#include <Glacier/ZActor.h>
#include <Glacier/ZCameraEntity.h>
#include <Glacier/ZCollision.h>
#include <Glacier/ZApplicationEngineWin32.h>
#include <Glacier/ZContentKitManager.h>
#include <Glacier/ZGameLoopManager.h>
#include <Glacier/ZHitman5.h>
#include <Glacier/ZModule.h>
#include <Glacier/ZObject.h>
#include <Glacier/ZOutfit.h>
#include <Glacier/ZScene.h>
#include <Glacier/ZSpatialEntity.h>
#include <Glacier/ZItem.h>
#include <Glacier/ZWorldInventory.h>

using namespace versus;
using Clock = std::chrono::steady_clock;

// Seconds on our own clock; also the time base we stamp outgoing snapshots with.
double Versus::Now() {
    static const auto s_Start = Clock::now();
    return std::chrono::duration<double>(Clock::now() - s_Start).count() + 1.0;
}

static void SetDeafAndBlind(ZActor* p_Actor, bool p_On);

namespace {

constexpr double kPlayerDelay = 0.1; // play the opponent back this far in the past
}

namespace {

bool IsZero(const uint8_t (&p_Bytes)[16]) {
    for (uint8_t b : p_Bytes)
        if (b) return false;
    return true;
}

std::string Hex(const uint8_t* p_Bytes, size_t p_Len) {
    static const char* s_Digits = "0123456789abcdef";
    std::string s_Out;
    for (size_t i = 0; i < p_Len; ++i) {
        s_Out.push_back(s_Digits[p_Bytes[i] >> 4]);
        s_Out.push_back(s_Digits[p_Bytes[i] & 15]);
    }
    return s_Out;
}

// ZHM5Health::SetHitPoints(float) in HITMAN3.exe 3.300 (0x140126d10). Clamps to [0, max], re-encrypts
// the value, fires the health-changed event and, at 0 HP, runs the owner's death handling.
// Found with Ghidra; located at runtime by pattern so it survives minor relocations.
using SetHitPoints_t = void (*)(ZHM5Health* th, float p_HitPoints);
constexpr const char* kSetHitPointsPattern =
    "40 55 53 56 57 48 8D AC 24 ?? ?? ?? ?? 48 81 EC ?? ?? ?? ?? 0F 29 B4 24 ?? ?? ?? ?? "
    "0F 28 D1 48 8B F1 E8 ?? ?? ?? ?? 0F 10 8E 28 02 00 00";

SetHitPoints_t FindSetHitPoints() {
#ifdef __APPLE__
    return mac::Engine<SetHitPoints_t>(kZHM5Health_SetHitPoints);
#else
    static SetHitPoints_t s_Fn = reinterpret_cast<SetHitPoints_t>(scan::FindPattern(kSetHitPointsPattern));
    return s_Fn;
#endif
}

float HitPoints(const ZHM5Health* p_Health) {
#ifdef __APPLE__
    return mac::HitPoints(p_Health);
#else
    return Functions::ZHM5Health_GetHP->Call(p_Health);
#endif
}

// Changes only a character's visible body (0x140e26200 in 3.300.1); ZActor::SetOutfit calls it with
// the outfit's model resource. SetOutfit itself also changes what the NPC *is* (role, dialogue,
// reactions), and an NPC that is "dressed as 47" crashes the game's AI in several places.
using SetBody_t = void (*)(void* p_Body, uint64_t p_Resource);
constexpr const char* kSetBodyPattern =
    "48 89 5C 24 08 48 89 74 24 18 48 89 54 24 10 57 48 81 EC 80 00 00 00 8B 41 6C 4C 8B C2 8B F2 "
    "48 8B DA 8B 51 68 48 8B F9 48 C1 E2 20 48 C1 E6 20";

SetBody_t FindSetBody() {
#ifdef __APPLE__
    return mac::Engine<SetBody_t>(kZOutfitController_SetResource);
#else
    static auto s_Fn = reinterpret_cast<SetBody_t>(scan::FindPattern(kSetBodyPattern));
    return s_Fn;
#endif
}

bool SetLook(ZActor* p_Actor, const ZRuntimeResourceID& p_Model) {
    static_assert(sizeof(ZRuntimeResourceID) == 8);
    uint64_t s_Resource;
    std::memcpy(&s_Resource, &p_Model, 8);
    auto* s_Character = reinterpret_cast<uint8_t*>(p_Actor->m_rCharacter.m_pInterfaceRef);
    if (!FindSetBody() || !s_Character || s_Resource == ~0ull) return false;
    void* s_Body;
    std::memcpy(&s_Body, s_Character + 0xC0, sizeof(s_Body));
    if (!s_Body) return false;
    FindSetBody()(s_Body, s_Resource);
    return true;
}

// The model an outfit uses for a kind of wearer (47 = HeroA, NPCs = Actor), as the engine picks it.
const ZRuntimeResourceID* ModelOf(ZGlobalOutfitKit* p_Kit, int p_Charset, int p_Variation, ECharSetCharacterType p_Wearer) {
    if (!p_Kit || p_Kit->m_aCharSets.size() == 0) return nullptr;
    const auto s_Set = std::clamp<int>(p_Charset, 0, static_cast<int>(p_Kit->m_aCharSets.size()) - 1);
    auto* s_Collection = p_Kit->m_aCharSets[s_Set].m_pInterfaceRef;
    if (!s_Collection || static_cast<size_t>(p_Wearer) >= s_Collection->m_aCharacters.size()) return nullptr;
    auto* s_Type = s_Collection->m_aCharacters[static_cast<size_t>(p_Wearer)].m_pInterfaceRef;
    if (!s_Type || s_Type->m_aVariations.size() == 0) return nullptr;
    const auto s_Var = std::clamp<int>(p_Variation, 0, static_cast<int>(s_Type->m_aVariations.size()) - 1);
    auto* s_Variation = s_Type->m_aVariations[s_Var].m_pInterfaceRef;
    return s_Variation ? &s_Variation->m_Outfit : nullptr;
}

// True while 47 is physically grappling this NPC (choking, neck snap, ...). Found by comparing an
// NPC's memory before and during a takedown in 3.300.1; both fields are at their idle values for
// every other NPC in the level.
bool IsGrappled(ZActor* p_Actor) {
    int32_t s_State, s_Hold;
    std::memcpy(&s_State, reinterpret_cast<const uint8_t*>(p_Actor) + 0x1188, 4);
    std::memcpy(&s_Hold, reinterpret_cast<const uint8_t*>(p_Actor) + 0x1350, 4);
    return s_State == 2 && s_Hold != 0;
}

ZSpatialEntity* SpatialOf(const TEntityRef<ZActor>& p_Actor) {
    if (!p_Actor) return nullptr;
    return p_Actor.m_entityRef.QueryInterface<ZSpatialEntity>();
}

} // namespace

Versus::~Versus() {
    if (m_FrameUpdateRegistered) {
        const ZMemberDelegate<Versus, void(const SGameUpdateEvent&)> s_Delegate(this, &Versus::OnFrameUpdate);
        Globals::GameLoopManager->UnregisterFrameUpdate(s_Delegate, 1, EUpdateMode::eUpdatePlayMode);
        const ZMemberDelegate<Versus, void(const SGameUpdateEvent&)> s_Always(this, &Versus::OnAlwaysUpdate);
        Globals::GameLoopManager->UnregisterFrameUpdate(s_Always, 0, EUpdateMode::eUpdateAlways);
        const ZMemberDelegate<Versus, void(const SGameUpdateEvent&)> s_Late(this, &Versus::OnLateUpdate);
        Globals::GameLoopManager->UnregisterFrameUpdate(s_Late, 10000, EUpdateMode::eUpdatePlayMode);
        const ZMemberDelegate<Versus, void(const SGameUpdateEvent&)> s_Early(this, &Versus::OnEarlyUpdate);
        Globals::GameLoopManager->UnregisterFrameUpdate(s_Early, -10000, EUpdateMode::eUpdatePlayMode);
    }
    m_Net.Stop();
    pose::Uninstall();
    actgate::Uninstall();
    trespass::Remove();
    if (m_Hosting) versus_host_stop();
}

void Versus::Log(const std::string& p_Line) {
#ifdef __APPLE__
    mac::Log(p_Line);
#else
    static std::mutex s_Mutex;
    static std::ofstream s_File("versus.log", std::ios::app);
    std::scoped_lock s_Lock(s_Mutex);
    const auto s_Now = std::chrono::system_clock::now().time_since_epoch();
    const auto s_Ms = std::chrono::duration_cast<std::chrono::milliseconds>(s_Now).count();
    s_File << '[' << s_Ms / 1000 << '.' << s_Ms % 1000 << "] " << p_Line << std::endl;
    Logger::Info("[Versus] {}", p_Line);
#endif
}

void Versus::Init() {
    Hooks::ZEntitySceneContext_ClearScene->AddDetour(this, &Versus::OnClearScene);
}

void Versus::OnEngineInitialized() {
    m_NpcSync.log = [this](const std::string& l) { Log(l); };
    m_Debug = GetSettingBool("debug", "enabled", false);
#ifndef __APPLE__
    if (m_Debug) crashlog::Install();
#endif

    Log(std::string("SetHitPoints ") + (FindSetHitPoints() ? "found" : "NOT found"));
    Log("engine initialized; press F5 for the Versus menu");
    LoadMenuSettings();

    const ZMemberDelegate<Versus, void(const SGameUpdateEvent&)> s_Always(this, &Versus::OnAlwaysUpdate);
    Globals::GameLoopManager->RegisterFrameUpdate(s_Always, 0, EUpdateMode::eUpdateAlways);
    const ZMemberDelegate<Versus, void(const SGameUpdateEvent&)> s_Delegate(this, &Versus::OnFrameUpdate);
    Globals::GameLoopManager->RegisterFrameUpdate(s_Delegate, 1, EUpdateMode::eUpdatePlayMode);
    const ZMemberDelegate<Versus, void(const SGameUpdateEvent&)> s_Late(this, &Versus::OnLateUpdate);
    Globals::GameLoopManager->RegisterFrameUpdate(s_Late, 10000, EUpdateMode::eUpdatePlayMode);
    const ZMemberDelegate<Versus, void(const SGameUpdateEvent&)> s_Early(this, &Versus::OnEarlyUpdate);
    Globals::GameLoopManager->RegisterFrameUpdate(s_Early, -10000, EUpdateMode::eUpdatePlayMode);
    m_FrameUpdateRegistered = true;
}

bool Versus::IsInScene() const {
    if (!Globals::Hitman5Module || !Globals::Hitman5Module->m_pEntitySceneContext) return false;
    if (!Globals::Hitman5Module->m_pEntitySceneContext->m_pScene) return false;
#ifdef __APPLE__
    if (Globals::Hitman5Module->m_pEntitySceneContext->m_LoadingStage != ESceneLoadingStage::eLoading_ScenePlaying) return false;
#else
    if (!Globals::ApplicationEngineWin32 || !*Globals::ApplicationEngineWin32) return false;
    if (!(*Globals::ApplicationEngineWin32)->m_bSceneLoaded) return false;
#endif
    return static_cast<bool>(SDK()->GetLocalPlayer());
}

void Versus::DropProxy() {
    m_ProxyDriven = false;
    if (m_Proxy && m_Grappling) pose::Capture(pose::KeyOf(m_Proxy.m_pInterfaceRef), false);
    m_Grappling = false;
    if (m_Proxy) {
        RemoveShownItem();
        ZActor* a = m_Proxy.m_pInterfaceRef;
        pose::ClearPuppet(pose::KeyOf(a));
        // Back to being an ordinary guest: own looks, own brain.
        if (a->IsAlive()) SetDeafAndBlind(a, false);
        if (m_ProxyRedressed && a->IsAlive())
            if (const auto* s_Own = ModelOf(a->m_rOutfit.m_pInterfaceRef, a->m_nOutfitCharset, a->m_nOutfitVariation, ECharSetCharacterType::ECSCT_Actor))
                SetLook(a, *s_Own);
        actgate::Hold(a, false);
    }
    m_ProxyRedressed = false;
    m_Proxy = {};
    m_StandinId = 0;
}

void Versus::ResetRound() {
    m_ProxyDriven = false;
    m_Grappling = false;
    m_HeldUntil = -1;
    m_HeldApplied = false;
    m_LiveAt = -1;
    m_MovedAt = 0.0;
    m_StartPending = false;
    trespass::Reset();
    m_Scattered = false;
    m_ShownItem = {};
    m_ShownId = ZRepositoryID {};
    m_ShownTicket = 0;
    // Called when a scene is entered or left: every engine pointer we held is gone.
    m_Proxy = {};
    m_StandinId = 0;
    pose::ClearAll();
    actgate::Clear();
    m_NpcSync.Reset();
    m_PeerBuffer.Clear();
    m_PeerClock.Reset();
    m_PeerInSceneSince = -1;
    m_ProxyKilledBySync = false;
    m_RejectedProxies.clear();
    m_ProxyRedressed = false;
    m_ProxyOffSince = {};
    m_KillSent = false;
    m_LocalDead = false;
    m_AppliedCharset = m_AppliedVariation = -1;
    std::memset(m_AppliedOutfit, 0, sizeof(m_AppliedOutfit));
}

Versus::Peer* Versus::CurrentPeer() {
    if (m_PeerId == 0) return nullptr;
    const auto s_It = m_Peers.find(m_PeerId);
    return s_It == m_Peers.end() ? nullptr : &s_It->second;
}

void Versus::FillLocalState(PlayerState& p_State) {
    p_State = {};
    const auto s_Hitman = SDK()->GetLocalPlayer();
    if (!s_Hitman) return;

    if (const auto* s_Spatial = s_Hitman.m_entityRef.QueryInterface<ZSpatialEntity>()) {
        const SMatrix s_Matrix = s_Spatial->GetObjectToWorldMatrix();
        static_assert(sizeof(SMatrix) == sizeof(p_State.matrix));
        std::memcpy(p_State.matrix, &s_Matrix, sizeof(p_State.matrix));
    }

    ZHitman5* s_Hitman5 = s_Hitman.m_pInterfaceRef;
    if (s_Hitman5->m_rOutfitKit.m_pInterfaceRef) {
        static_assert(sizeof(ZRepositoryID) == 16);
        std::memcpy(p_State.outfit, &s_Hitman5->m_rOutfitKit.m_pInterfaceRef->m_sId, 16);
        p_State.charset = s_Hitman5->m_nOutfitCharset;
        p_State.variation = s_Hitman5->m_nOutfitVariation;
    }

    bool s_Alive = !m_LocalDead;
    if (s_Hitman5->m_pHealth && HitPoints(s_Hitman5->m_pHealth) <= 0.f) s_Alive = false;
    p_State.flags = kFlagInScene | (s_Alive ? kFlagAlive : 0);
    p_State.standin = m_StandinId;
    p_State.time = static_cast<uint32_t>(Now() * 1000.0);
}

void Versus::HandleMessage(const InMsg& p_Msg) {
    switch (p_Msg.type) {
        case MsgType::Connected:
            Log("connected to match server");
            break;
        case MsgType::Disconnected:
            Log("disconnected from match server");
            LeaveMatch();
            m_MyId = 0;
            break;
        case MsgType::Welcome:
            m_MyId = p_Msg.a;
            Log("welcome, my id = " + std::to_string(m_MyId));
            break;
        case MsgType::Rooms: {
            std::scoped_lock s_Lock(m_LobbyMutex);
            m_Lobby.rooms = p_Msg.rooms;
            break;
        }
        case MsgType::Room: {
            if (p_Msg.room.id == 0) LeaveMatch();
            std::scoped_lock s_Lock(m_LobbyMutex);
            m_Lobby.room = p_Msg.room;
            break;
        }
        case MsgType::Load:
            m_LoadMap = p_Msg.name; // done in OnAlwaysUpdate, outside message handling
            m_LoadStart = p_Msg.a ? PickStart(p_Msg.name.c_str(), p_Msg.a, p_Msg.b) : nullptr;
            break;
        case MsgType::Go:
            m_LiveAt = Now() + p_Msg.a;
            if (m_InScene && !m_Scattered && !m_LoadStart && m_MyId > m_PeerId && m_PeerId) Scatter();
            if (!m_Scattered) GiveLoadout();
            m_Scattered = true;
            Log("everyone is in; the hunt begins in " + std::to_string(p_Msg.a) + " s");
            break;
        case MsgType::PeerHeld: {
            HeldFrame f;
            if (!m_InScene || p_Msg.data.size() < sizeof(f)) break;
            std::memcpy(&f, p_Msg.data.data(), sizeof(f));
            const double s_Sent = f.time / 1000.0;
            if (Now() > m_HeldUntil) { // a new hold
                Log("being grabbed by #" + std::to_string(p_Msg.a));
                m_HeldBuffer.Clear();
                m_HeldClock.Reset();
            }
            m_HeldClock.Observe(s_Sent, Now());
            Snapshot s_Snap;
            s_Snap.time = s_Sent;
            std::memcpy(s_Snap.matrix, f.matrix, sizeof(f.matrix));
            pose::Decode(f.pose, s_Snap.pose);
            s_Snap.hasPose = true;
            m_HeldBuffer.Push(std::move(s_Snap));
            m_HeldUntil = Now() + 0.4;
            break;
        }
        case MsgType::PeerJoined:
            m_LiveAt = -1; // the next round starts with the server's GO
            if (p_Msg.a == m_PeerId && m_InScene) { // back for another round
                DropProxy();
                m_KillSent = false;
                m_ProxyKilledBySync = false;
                m_AppliedCharset = m_AppliedVariation = -1;
                std::memset(m_AppliedOutfit, 0, sizeof(m_AppliedOutfit));
                m_PeerBuffer.Clear();
                m_Peers[p_Msg.a].m_HasState = false;
            }
            m_Peers[p_Msg.a].m_Alive = true;
            m_Peers[p_Msg.a].m_Name = p_Msg.name;
            if (m_PeerId == 0) {
                m_PeerId = p_Msg.a;
                m_KillSent = false; // new opponent, new hunt
                m_ProxyKilledBySync = false;
            }
            Log("peer #" + std::to_string(p_Msg.a) + " joined (" + p_Msg.name + ")");
            break;
        case MsgType::PeerLeft:
            Log("peer #" + std::to_string(p_Msg.a) + " left");
            m_Peers.erase(p_Msg.a);
            if (m_PeerId == p_Msg.a) {
                m_PeerId = m_Peers.empty() ? 0 : m_Peers.begin()->first;
                DropProxy();
                m_NpcSync.Release();
                m_PeerBuffer.Clear();
                m_PeerClock.Reset();
                m_PeerInSceneSince = -1;
                m_KillSent = false;
                m_ProxyKilledBySync = false;
                m_AppliedCharset = m_AppliedVariation = -1;
                std::memset(m_AppliedOutfit, 0, sizeof(m_AppliedOutfit));
            }
            break;
        case MsgType::PeerState: {
            auto& s_Peer = m_Peers[p_Msg.a];
            if (!s_Peer.m_HasState)
                Log("first state from peer #" + std::to_string(p_Msg.a) + " outfit=" + Hex(p_Msg.state.outfit, 16));
            s_Peer.m_State = p_Msg.state;
            s_Peer.m_Item = p_Msg.item;
            s_Peer.m_HasState = true;
            s_Peer.m_Alive = (p_Msg.state.flags & kFlagAlive) != 0;
            if (m_PeerId == 0) m_PeerId = p_Msg.a;
            if (p_Msg.a == m_PeerId && (p_Msg.state.flags & kFlagInScene)) {
                const double s_Sent = p_Msg.state.time / 1000.0;
                m_PeerClock.Observe(s_Sent, Now());
                Snapshot s_Snap;
                s_Snap.time = s_Sent;
                std::memcpy(s_Snap.matrix, p_Msg.state.matrix, sizeof(s_Snap.matrix));
                if (p_Msg.hasPose) {
                    pose::Decode(p_Msg.pose, s_Snap.pose);
                    s_Snap.hasPose = true;
                }
                m_PeerBuffer.Push(std::move(s_Snap));
                if (m_PeerInSceneSince < 0) m_PeerInSceneSince = Now();
            }
            break;
        }
        case MsgType::PeerNpcs:
            if (m_InScene && p_Msg.a == m_PeerId) m_NpcSync.OnNpcs(p_Msg.data, Now());
            break;
        case MsgType::PeerBodies:
            if (m_InScene && p_Msg.a == m_PeerId) m_NpcSync.OnBodies(p_Msg.data, Now());
            break;
        case MsgType::PeerNpcDown:
            if (m_InScene) m_NpcSync.OnNpcDown(p_Msg.data);
            break;
        case MsgType::Died:
            Log("I was eliminated by #" + std::to_string(p_Msg.a));
            m_LocalDead = true;
            ReleaseFromHold();
            KillLocalPlayer();
            break;
        case MsgType::MatchOver: {
            const bool s_Won = p_Msg.a == m_MyId;
            Log("match over: winner #" + std::to_string(p_Msg.a) + ", loser #" + std::to_string(p_Msg.b));
            m_Banner = s_Won ? "TARGET ELIMINATED - YOU WIN" : (m_LocalDead ? "YOU WERE ELIMINATED" : "YOU DIED - YOU LOSE");
            m_BannerUntil = Clock::now() + std::chrono::seconds(10);
            if (auto it = m_Peers.find(s_Won ? p_Msg.b : p_Msg.a); it != m_Peers.end() && s_Won) it->second.m_Alive = false;
            break;
        }
        default:
            break;
    }
}

void Versus::AdoptProxy(const TEntityRef<ZActor>& p_Actor, const std::string& p_Why) {
    m_Proxy = p_Actor;
    m_StandinId = ActorId(p_Actor.m_pInterfaceRef);
    m_Grappling = false;
    m_ProxyRedressed = false;
    actgate::Hold(p_Actor.m_pInterfaceRef, true); // a player is its brain now
    // Let the proxy render in whatever room the other player is in (like the SDK's Hitmen prototype).
#ifdef __APPLE__
    if (auto* sp = SpatialOf(m_Proxy)) {
        sp->m_eRoomBehaviour = ZSpatialEntity::ERoomBehaviour::ROOM_DYNAMIC;
        mac::Engine<void (*)(ZSpatialEntity*)>(kZSpatialEntity_OnRoomBehaviourChanged)(sp);
    }
#else
    m_Proxy.m_entityRef.SetProperty("m_eRoomBehaviour", ZSpatialEntity::ERoomBehaviour::ROOM_DYNAMIC);
#endif
    if (m_Debug) {
        char l[96];
        std::snprintf(l, sizeof(l), "debug: hitman %p standin %p", (void*) SDK()->GetLocalPlayer().m_pInterfaceRef, (void*) p_Actor.m_pInterfaceRef);
        Log(l);
    }
    Log("proxy acquired: actor '" + std::string(m_Proxy.m_pInterfaceRef->m_sActorName.c_str()) + "', " + p_Why);
}

// An NPC's combined AI modifiers sit at +0xE4 of its knowledge (0x140439ec0 writes them, in 3.300.1); "deaf and blind"
// is one of the engine's own. Without it the stand-in is a witness who exists in no other game: whatever the player
// does in front of the opponent, he gets "compromised" by nobody.
static void SetDeafAndBlind(ZActor* p_Actor, bool p_On) {
    auto* s_Knowledge = static_cast<IActor*>(p_Actor)->Knowledge();
    if (!s_Knowledge) return;
    auto& s_Modifiers = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(s_Knowledge) + 0xE4);
    const auto s_Bit = static_cast<uint32_t>(EAIModifiers::AIM_DeafAndBlind);
    s_Modifiers = p_On ? s_Modifiers | s_Bit : s_Modifiers & ~s_Bit;
}

static bool IsEnforcer(const ZActor* p_Actor) {
    const auto* s_Outfit = p_Actor->m_rOutfit.m_pInterfaceRef;
    return p_Actor->m_bIsActiveEnforcer || p_Actor->m_bIsPotentialEnforcer || p_Actor->m_bIsDynamicEnforcer || p_Actor->m_bActiveSentry ||
        (s_Outfit && s_Outfit->m_eActorType != EActorType::eAT_Civilian);
}

// With a server that does not hand out starting places, both enter the level at the same spot. The one with the higher id starts among the guests a
// little way off instead: where a civilian on the same floor is standing.
void Versus::MovePlayer(const SMatrix& p_To) {
    const auto s_Me = SDK()->GetLocalPlayer();
    auto* sp = s_Me ? s_Me.m_entityRef.QueryInterface<ZSpatialEntity>() : nullptr;
    if (!sp) return;
    sp->SetObjectToWorldMatrixFromEditor(p_To);
    m_MovedAt = Now();
    m_CameraNearSince = 0.0;
    WatchCamera();
}

// The game's camera follows 47 but never passes through solid things, so after a jump it can stay behind for good.
// A level also opens with a fixed shot that only ends at the first input, and nothing here takes hold before that.
// So after a move, keep putting the camera back behind him until it has stayed with him for a second.
void Versus::WatchCamera() {
    if (m_MovedAt <= 0.0) return;
    const auto s_Me = SDK()->GetLocalPlayer();
    const auto* sp = s_Me ? s_Me.m_entityRef.QueryInterface<ZSpatialEntity>() : nullptr;
    auto* s_Camera = Functions::GetCurrentCamera->Call();
    if (!sp || !s_Camera) return;
    const SMatrix m = sp->GetObjectToWorldMatrix();
    SMatrix c = s_Camera->GetObjectToWorldMatrix();
    const float dx = c.Trans.x - m.Trans.x, dy = c.Trans.y - m.Trans.y, dz = c.Trans.z - m.Trans.z;
    if (dx * dx + dy * dy + dz * dz < 25.f) {
        if (m_CameraNearSince <= 0.0) m_CameraNearSince = Now();
        if (Now() - m_CameraNearSince > 1.0) {
            m_MovedAt = 0.0;
            Log("camera is with the player");
        }
        return;
    }
    m_CameraNearSince = 0.0;
    // A camera looks along its -Z axis, so "behind" is +Z; keep the direction it is looking in.
    const float n = std::max(0.01f, std::sqrt(c.ZAxis.x * c.ZAxis.x + c.ZAxis.y * c.ZAxis.y));
    c.Trans.x = m.Trans.x + c.ZAxis.x / n * 1.8f;
    c.Trans.y = m.Trans.y + c.ZAxis.y / n * 1.8f;
    c.Trans.z = m.Trans.z + 1.7f;
    s_Camera->SetObjectToWorldMatrixFromEditor(c);
}

// See the separate start through. Sapienza, for one, starts 47 on a bench and pulls him back to it at first, so move
// him again (he gets up with Space, as the game tells him). If he turns out to be trespassing, try another place.
void Versus::WatchStart() {
    if (!m_StartPending || Now() < m_StartRetry) return;
    const auto s_Me = SDK()->GetLocalPlayer();
    const auto* sp = s_Me ? s_Me.m_entityRef.QueryInterface<ZSpatialEntity>() : nullptr;
    if (!sp) return;
    auto s_Move = [&](const char* p_Why) {
        if (m_StartSpots.empty()) {
            m_StartPending = false;
            return Log("no other starting point left");
        }
        Log(p_Why);
        m_StartSettled = 0.0;
        m_StartRetry = Now() + 0.75;
        MovePlayer(m_StartSpots.back());
    };
    const SMatrix m = sp->GetObjectToWorldMatrix();
    const float dx = m.Trans.x - m_StartFrom.Trans.x, dy = m.Trans.y - m_StartFrom.Trans.y;
    if (dx * dx + dy * dy < 9.f) {
        return s_Move("pulled back to the usual start; moving again");
    }
    if (trespass::Active() && !m_StartNear) {
        m_StartSpots.pop_back();
        return s_Move("that place is off limits; trying another");
    }
    if (m_StartSettled <= 0.0) m_StartSettled = Now();
    if (Now() - m_StartSettled < 2.0) return;
    m_StartPending = false;
    Log("start settled");
}

void Versus::Scatter() {
    auto* s_Manager = Globals::ActorManager;
    const auto s_Me = SDK()->GetLocalPlayer();
    ZSpatialEntity* sp = s_Me ? s_Me.m_entityRef.QueryInterface<ZSpatialEntity>() : nullptr;
    if (!s_Manager || !sp) return;
    SMatrix s_Mine = sp->GetObjectToWorldMatrix();
    std::vector<SMatrix> s_Spots;
    bool s_Near = false;
    for (size_t i = 0; i < s_Manager->m_enabledActors.size(); ++i) {
        const auto& r = s_Manager->m_enabledActors[i];
        ZActor* a = r.m_pInterfaceRef;
        const ZSpatialEntity* s_Spatial = a ? SpatialOf(r) : nullptr;
        if (!s_Spatial || a == m_Proxy.m_pInterfaceRef || !a->IsAlive() || a->IsPacified() || IsEnforcer(a)) continue;
        const SMatrix m = s_Spatial->GetObjectToWorldMatrix();
        const float dx = m.Trans.x - s_Mine.Trans.x, dy = m.Trans.y - s_Mine.Trans.y, dz = m.Trans.z - s_Mine.Trans.z;
        const float d = std::sqrt(dx * dx + dy * dy);
        if (d > 20.f && d < 60.f && std::fabs(dz) < 2.f) s_Spots.push_back(m);
    }
    // Where nearly everybody is a guard (Colorado) there is no such place: take open ground near the usual start.
    // The nearest rings go in first, because the last entry is tried first.
    if (s_Spots.empty() && *Globals::CollisionManager) {
        auto s_Ray = [](const float4& p_From, const float4& p_To, ZRayQueryOutput& p_Out) {
            ZRayQueryInput s_In { .m_vFrom = p_From, .m_vTo = p_To };
            return (*Globals::CollisionManager)->RayCastClosestHit(s_In, &p_Out) && p_Out.m_pBlockingSpatialEntity.m_pInterfaceRef;
        };
        for (const float r : { 6.f, 9.f, 13.f, 18.f })
            for (int k = 0; k < 16; ++k) {
                const float a = static_cast<float>(k) * 0.3927f;
                const float4 s_Eye(s_Mine.Trans.x + std::cos(a) * 0.8f, s_Mine.Trans.y + std::sin(a) * 0.8f, s_Mine.Trans.z + 1.2f, 1.f); // outside his own body
                const float4 s_Over(s_Mine.Trans.x + std::cos(a) * r, s_Mine.Trans.y + std::sin(a) * r, s_Mine.Trans.z + 1.2f, 1.f);
                const float4 s_Under(s_Over.x, s_Over.y, s_Mine.Trans.z - 1.5f, 1.f);
                ZRayQueryOutput s_Wall {}, s_Ground {};
                if (s_Ray(s_Eye, s_Over, s_Wall) || !s_Ray(s_Over, s_Under, s_Ground)) continue;
                SMatrix m = s_Mine;
                m.Trans.x = s_Over.x;
                m.Trans.y = s_Over.y;
                m.Trans.z = s_Ground.m_vPosition.z + 0.05f;
                s_Spots.push_back(m);
            }
        s_Near = true;
    }
    if (s_Spots.empty()) return Log("no second starting point found");
    if (!s_Near) std::shuffle(s_Spots.begin(), s_Spots.end(), std::mt19937(std::random_device {}()));
    const SMatrix t = s_Spots.back();
    m_StartFrom = s_Mine;
    m_StartSpots = s_Spots;
    m_StartNear = s_Near;
    m_StartPending = true;
    m_StartSettled = 0.0;
    m_StartRetry = Now() + 0.75;
    MovePlayer(t);
    char l[96];
    std::snprintf(l, sizeof(l), "starting at %.1f, %.1f, %.1f (one of %zu places)", t.Trans.x, t.Trans.y, t.Trans.z, s_Spots.size());
    Log(l);
}

bool Versus::AcquireProxy() {
    auto* s_Manager = Globals::ActorManager;
    if (!s_Manager) return false;

    static auto s_LastReport = Clock::time_point {};
    const bool s_Report = Clock::now() - s_LastReport > std::chrono::seconds(5);
    if (s_Report) {
        s_LastReport = Clock::now();
        Log("actor lists: activated=" + std::to_string(s_Manager->m_activatedActors.size()) +
            " alive=" + std::to_string(s_Manager->m_aliveActors.size()) +
            " byDistance=" + std::to_string(s_Manager->m_aliveActorsByDistanceToHM.size()));
    }

    const auto s_Hitman = SDK()->GetLocalPlayer();
    const auto* s_HitmanSpatial = s_Hitman ? s_Hitman.m_entityRef.QueryInterface<ZSpatialEntity>() : nullptr;
    if (!s_HitmanSpatial) return false;
    const SMatrix s_HitmanMatrix = s_HitmanSpatial->GetObjectToWorldMatrix();

    // Both games must sacrifice the same NPC, or each player would see the other's stand-in twice.
    // The player with the lower id chooses; the other one waits for that choice briefly.
    const Peer* s_Peer = CurrentPeer();
    if (s_Peer && m_PeerId < m_MyId) {
        const auto s_Theirs = s_Peer->m_State.standin ? m_NpcSync.Find(s_Peer->m_State.standin) : TEntityRef<ZActor> {};
        ZActor* a = s_Theirs.m_pInterfaceRef;
        if (a && a->IsAlive() && !a->IsPacified() && !m_RejectedProxies.contains(a) && SpatialOf(s_Theirs)) {
            AdoptProxy(s_Theirs, "same as the other player's");
            return true;
        }
        if (Now() - m_PeerInSceneSince < 3.0) return false;
    }

    // Pick the nearest living, conscious NPC to stand in for the other player.
    const TEntityRef<ZActor>* s_Best = nullptr;
    float s_BestDist = 1e30f;
    auto s_Consider = [&](const TEntityRef<ZActor>& p_Ref) {
        ZActor* s_Actor = p_Ref.m_pInterfaceRef;
        if (!s_Actor || !s_Actor->IsAlive() || s_Actor->IsPacified()) return;
        if (m_RejectedProxies.contains(s_Actor) || s_Actor->m_bContractTarget) return;
        // Needs (nearly) all of 47's body bones, or his moves can't be shown.
        if (m_PoseHooked && pose::MatchingBones(pose::KeyOf(s_Actor)) + 2 < pose::kBoneCount) return;
        const ZSpatialEntity* s_Spatial = SpatialOf(p_Ref);
        if (!s_Spatial) return;
        const SMatrix m = s_Spatial->GetObjectToWorldMatrix();
        const float dx = m.Trans.x - s_HitmanMatrix.Trans.x, dy = m.Trans.y - s_HitmanMatrix.Trans.y,
                    dz = m.Trans.z - s_HitmanMatrix.Trans.z;
        float d = dx * dx + dy * dy + dz * dz;
        if (s_Actor->m_rOutfit.m_pInterfaceRef && s_Actor->m_rOutfit.m_pInterfaceRef->m_bIsFemale) d += 1e6f; // 47's build, if possible
        // Never a guard or anyone else who sees through disguises: his brain stays awake in there, and
        // the player would be recognised by somebody who isn't in the other player's game.
        if (IsEnforcer(s_Actor)) d += 1e8f;
        if (d < s_BestDist) {
            s_BestDist = d;
            s_Best = &p_Ref;
        }
    };

    // Only enabled actors respond to transforms (disabled ones get parked under the map).
    for (size_t i = 0; i < s_Manager->m_enabledActors.size(); ++i) s_Consider(s_Manager->m_enabledActors[i]);
    if (!s_Best) return false;

    AdoptProxy(*s_Best, "nearest suitable");
    return true;
}

void Versus::ApplyOutfitToProxy(const PlayerState& p_State) {
    if (IsZero(p_State.outfit)) return;
    if (std::memcmp(p_State.outfit, m_AppliedOutfit, 16) == 0 && p_State.charset == m_AppliedCharset &&
        p_State.variation == m_AppliedVariation)
        return;

    ZActor* s_Actor = m_Proxy.m_pInterfaceRef;
    if (!s_Actor || !Globals::ContentKitManager) return;

    // Remember the attempt either way so a bad outfit isn't retried every frame.
    std::memcpy(m_AppliedOutfit, p_State.outfit, 16);
    m_AppliedCharset = p_State.charset;
    m_AppliedVariation = p_State.variation;

    ZRepositoryID s_Id;
    std::memcpy(&s_Id, p_State.outfit, 16);
    const auto s_KitIt = Globals::ContentKitManager->m_repositoryGlobalOutfitKits.find(s_Id);
    if (s_KitIt == Globals::ContentKitManager->m_repositoryGlobalOutfitKits.end()) {
        Log("outfit " + Hex(p_State.outfit, 16) + " not found in content kit manager");
        return;
    }

    // The other player is 47, so show the version of the outfit made for him.
    ZGlobalOutfitKit* s_Kit = s_KitIt->second.m_pInterfaceRef;
    const auto* s_Model = ModelOf(s_Kit, p_State.charset, p_State.variation, ECharSetCharacterType::ECSCT_HeroA);
    if (!s_Model) s_Model = ModelOf(s_Kit, p_State.charset, p_State.variation, ECharSetCharacterType::ECSCT_Actor);
    if (!s_Model || !SetLook(s_Actor, *s_Model)) {
        Log("could not show outfit " + Hex(p_State.outfit, 16));
        return;
    }
    m_ProxyRedressed = true;

    Log("proxy outfit set to " + Hex(p_State.outfit, 16) + " charset " + std::to_string(p_State.charset) +
        " variation " + std::to_string(p_State.variation));
}

void Versus::ApplyPeerToProxy(const Peer& p_Peer) {
    ZSpatialEntity* s_Spatial = SpatialOf(m_Proxy);
    if (!s_Spatial) return;

    Snapshot s_Snap;
    if (!m_PeerBuffer.Sample(m_PeerClock.ToRemote(Now()) - kPlayerDelay, s_Snap)) return;
    SMatrix s_Matrix;
    std::memcpy(&s_Matrix, s_Snap.matrix, sizeof(SMatrix));
    s_Spatial->SetObjectToWorldMatrixFromEditor(s_Matrix);
    m_ProxyMatrix = s_Matrix;
    m_ProxyDriven = true;
    if (s_Snap.hasPose) pose::SetPuppet(pose::KeyOf(m_Proxy.m_pInterfaceRef), std::make_shared<const pose::Pose>(s_Snap.pose));

    ApplyOutfitToProxy(p_Peer.m_State);
}

void Versus::CheckProxyEliminated() {
    ZActor* s_Actor = m_Proxy.m_pInterfaceRef;
    if (!s_Actor || m_KillSent || m_LocalDead || m_ProxyKilledBySync) return;
    if (const Peer* s_Peer = CurrentPeer(); !s_Peer || !s_Peer->m_Alive) return;
    if (s_Actor->IsDead() || s_Actor->IsPacified()) {
        if (!IsLive()) {
            // Killed before the round started: that doesn't count, take another stand-in.
            Log("stand-in went down before the round began; replacing it");
            m_RejectedProxies.insert(s_Actor);
            DropProxy();
            m_AppliedCharset = m_AppliedVariation = -1;
            std::memset(m_AppliedOutfit, 0, sizeof(m_AppliedOutfit));
            return;
        }
        Log(std::string("proxy eliminated (") + (s_Actor->IsDead() ? "dead" : "pacified") + "), claiming kill on #" +
            std::to_string(m_PeerId));
        m_Net.SendKill(m_PeerId);
        m_KillSent = true;
    }
}

void Versus::KillLocalPlayer() {
    const auto s_Hitman = SDK()->GetLocalPlayer();
    if (!s_Hitman || !s_Hitman.m_pInterfaceRef->m_pHealth) {
        Log("KillLocalPlayer: no local hitman / health");
        return;
    }
    ZHM5Health* s_Health = s_Hitman.m_pInterfaceRef->m_pHealth;
    const float s_Before = HitPoints(s_Health);
    if (const auto s_SetHitPoints = FindSetHitPoints()) {
        // The game's own setter: runs the normal death logic at 0 HP.
        s_SetHitPoints(s_Health, 0.f);
    }
    else {
        // Fallback: write the value directly (the SDK's TCheatProtect::Set miscompiles at -O2, so
        // use our byte-exact version). This zeroes HP but does not trigger death by itself.
        Log("KillLocalPlayer: SetHitPoints pattern not found, writing HP directly");
#ifndef __APPLE__
        cheatprotect::Set<float>(&s_Health->m_fHitPoints, 0.f);
#endif
    }
    Log("KillLocalPlayer: hp " + std::to_string(s_Before) + " -> " +
        std::to_string(HitPoints(s_Health)) + " (game getter)");
}

// Attacker's side: show the victim how he is being held, straight from our own animation.
void Versus::SendHold() {
    if (Now() - m_LastHoldSent < 0.033) return;
    ZActor* a = m_Proxy.m_pInterfaceRef;
    const ZSpatialEntity* sp = SpatialOf(m_Proxy);
    pose::Pose s_Pose;
    if (!IsLive() || !sp || !pose::GetCaptured(pose::KeyOf(a), s_Pose)) return;
    HeldFrame f {};
    f.to = m_PeerId;
    f.time = static_cast<uint32_t>(Now() * 1000.0);
    const SMatrix m = sp->GetObjectToWorldMatrix();
    std::memcpy(f.matrix, &m, sizeof(f.matrix));
    pose::Encode(s_Pose, f.pose);
    m_Net.SendHeld(f);
    m_LastHoldSent = Now();
}

// Victim's side: while held, our 47 is where and how the attacker has him.
void Versus::ApplyHold() {
    if (m_LocalDead || Now() > m_HeldUntil) return ReleaseFromHold();
    const auto s_Me = SDK()->GetLocalPlayer();
    ZSpatialEntity* sp = s_Me ? s_Me.m_entityRef.QueryInterface<ZSpatialEntity>() : nullptr;
    Snapshot s_Snap;
    if (!sp || !m_HeldBuffer.Sample(m_HeldClock.ToRemote(Now()) - 0.06, s_Snap)) return;
    std::memcpy(&m_HeldMatrix, s_Snap.matrix, sizeof(SMatrix));
    sp->SetObjectToWorldMatrixFromEditor(m_HeldMatrix);
    if (m_PoseHooked) pose::SetPuppet(pose::KeyOf(s_Me.m_pInterfaceRef), std::make_shared<const pose::Pose>(s_Snap.pose));
    m_HeldApplied = true;
}

void Versus::ReleaseFromHold() {
    if (!m_HeldApplied) return;
    m_HeldApplied = false;
    m_HeldUntil = -1;
    if (const auto s_Me = SDK()->GetLocalPlayer()) pose::ClearPuppet(pose::KeyOf(s_Me.m_pInterfaceRef));
    Log(m_LocalDead ? "hold ended: eliminated" : "hold ended: broke free");
}

void Versus::DebugKillProxy() {
    ZActor* s_Actor = m_Proxy.m_pInterfaceRef;
    if (!s_Actor) {
        Log("debug: no proxy to kill");
        return;
    }
    Log("debug: killing proxy");
    TEntityRef<IItem> s_Item;
    TEntityRef<ZSetpieceEntity> s_SetPiece;
    Functions::ZActor_KillActor->Call(s_Actor, s_Item, s_SetPiece, EDamageEvent::eDE_UNDEFINED, EDeathBehavior::eDB_IMPACT_ANIM);
}

// Debug: put 47 in the outfit of the nearest differently dressed NPC, to test disguise sync.
void Versus::DebugDisguise() {
    const auto s_Hitman = SDK()->GetLocalPlayer();
    auto* s_Manager = Globals::ActorManager;
    if (!s_Hitman || !s_Manager) return;
    PlayerState s_Me;
    FillLocalState(s_Me);
    ZActor* s_Best = nullptr;
    float s_BestDist = 1e30f;
    for (size_t i = 0; i < s_Manager->m_enabledActors.size(); ++i) {
        const auto& r = s_Manager->m_enabledActors[i];
        ZActor* a = r.m_pInterfaceRef;
        const ZSpatialEntity* sp = SpatialOf(r);
        if (!a || !sp || !a->m_rOutfit.m_pInterfaceRef || a->m_rOutfit.m_pInterfaceRef->m_bIsFemale || !a->m_rOutfit.m_pInterfaceRef->m_bHeroDisguiseAvailable || a == m_Proxy.m_pInterfaceRef || a->m_rOutfit.m_pInterfaceRef->m_bIsHitmanSuit) continue;
        // Only outfits that exist in a version for 47.
        ZGlobalOutfitKit* k = a->m_rOutfit.m_pInterfaceRef;
        auto* cs = k->m_aCharSets.size() ? k->m_aCharSets[0].m_pInterfaceRef : nullptr;
        auto* hero = cs ? cs->m_aCharacters[static_cast<size_t>(ECharSetCharacterType::ECSCT_HeroA)].m_pInterfaceRef : nullptr;
        if (!hero || hero->m_aVariations.size() == 0) continue;
        const SMatrix m = sp->GetObjectToWorldMatrix();
        const float dx = m.Trans.x - s_Me.matrix[12], dy = m.Trans.y - s_Me.matrix[13], d = dx * dx + dy * dy;
        if (d < s_BestDist && std::memcmp(&a->m_rOutfit.m_pInterfaceRef->m_sId, s_Me.outfit, 16) != 0) { s_BestDist = d; s_Best = a; }
    }
    if (!s_Best) return;
    Log("debug: disguising 47 as '" + std::string(s_Best->m_sActorName.c_str()) + "'");
    Functions::ZHitman5_SetOutfit->Call(s_Hitman.m_pInterfaceRef, s_Best->m_rOutfit, 0, 0, false, false);
}

// Debug: kill the nearest ordinary NPC, to test that deaths reach the other player.
void Versus::DebugKillNpc() {
    auto* s_Manager = Globals::ActorManager;
    PlayerState s_Me;
    FillLocalState(s_Me);
    ZActor* s_Best = nullptr;
    float s_BestDist = 1e30f;
    for (size_t i = 0; s_Manager && i < s_Manager->m_enabledActors.size(); ++i) {
        const auto& r = s_Manager->m_enabledActors[i];
        ZActor* a = r.m_pInterfaceRef;
        const ZSpatialEntity* sp = SpatialOf(r);
        if (!a || !sp || a == m_Proxy.m_pInterfaceRef || !a->IsAlive() || a->IsPacified() || a->m_bContractTarget) continue;
        const SMatrix m = sp->GetObjectToWorldMatrix();
        const float dx = m.Trans.x - s_Me.matrix[12], dy = m.Trans.y - s_Me.matrix[13], d = dx * dx + dy * dy;
        if (d < s_BestDist) { s_BestDist = d; s_Best = a; }
    }
    if (!s_Best) return;
    Log("debug: killing npc '" + std::string(s_Best->m_sActorName.c_str()) + "' id " + std::to_string(ActorId(s_Best)));
    TEntityRef<IItem> s_Item;
    TEntityRef<ZSetpieceEntity> s_SetPiece;
    Functions::ZActor_KillActor->Call(s_Best, s_Item, s_SetPiece, EDamageEvent::eDE_UNDEFINED, EDeathBehavior::eDB_IMPACT_ANIM);
}

// Debug: one command per line in versus-cmd.txt next to the game, removed once read.
//   kill | ko | wake   nearest standing (for wake: unconscious) NPC
//   body               stand next to the nearest body
//   goto x y z         teleport
//   bodies             log every body: character position, first ragdoll part, state
void Versus::RunDebugCommands() {
    static double s_Last = 0;
    if (Now() - s_Last < 0.2) return;
    s_Last = Now();
    std::ifstream f("versus-cmd.txt");
    if (!f) return;
    std::vector<std::string> s_Lines;
    for (std::string l; std::getline(f, l);) s_Lines.push_back(l);
    f.close();
    std::remove("versus-cmd.txt");
    auto* s_Manager = Globals::ActorManager;
    const auto s_Hitman = SDK()->GetLocalPlayer();
    ZSpatialEntity* s_Mine = s_Hitman ? s_Hitman.m_entityRef.QueryInterface<ZSpatialEntity>() : nullptr;
    if (!s_Manager || !s_Mine) return;
    for (const auto& c : s_Lines) {
        Log("cmd: " + c);
        SMatrix m = s_Mine->GetObjectToWorldMatrix();
        float x, y, z;
        if (std::sscanf(c.c_str(), "goto %f %f %f", &x, &y, &z) == 3) {
            m.Trans.x = x; m.Trans.y = y; m.Trans.z = z;
            MovePlayer(m);
            continue;
        }
        if (c == "die") { KillLocalPlayer(); continue; }
#ifndef __APPLE__
        if (c == "camera") { // where the camera objects keep world positions near 47
            const auto s_Eye = Functions::GetCurrentCamera->Call()->GetObjectToWorldMatrix().Trans;
            auto s_Scan = [&](const char* p_Name, const void* p_Object, size_t p_Size) {
                MEMORY_BASIC_INFORMATION mbi {};
                if (!p_Object || !VirtualQuery(p_Object, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) return;
                const auto s_End = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
                const auto s_Begin = reinterpret_cast<uintptr_t>(p_Object);
                p_Size = std::min<size_t>(p_Size, s_End - s_Begin);
                for (size_t o = 0; o + 12 <= p_Size; o += 4) {
                    float v[3];
                    std::memcpy(v, reinterpret_cast<const char*>(p_Object) + o, sizeof(v));
                    if (!(std::fabs(v[0] - s_Eye.x) < 2.5f && std::fabs(v[1] - s_Eye.y) < 2.5f && std::fabs(v[2] - s_Eye.z) < 2.5f)) continue;
                    char l[128];
                    std::snprintf(l, sizeof(l), "camera scan %s +0x%zx: %.3f %.3f %.3f", p_Name, o, v[0], v[1], v[2]);
                    Log(l);
                }
            };
            char l[128];
            std::snprintf(l, sizeof(l), "camera scan: me %.3f %.3f %.3f", m.Trans.x, m.Trans.y, m.Trans.z);
            Log(l);
            s_Scan("current", Functions::GetCurrentCamera->Call(), 0x6000);
            continue;
        }
#endif
        if (c == "proxy" && m_Proxy) {
            const ZActor* a = m_Proxy.m_pInterfaceRef;
            char l[200];
            std::snprintf(l, sizeof(l), "stand-in %s: active=%d potential=%d dynamic=%d sentry=%d type=%d", a->m_sActorName.c_str(), (int) a->m_bIsActiveEnforcer,
                (int) a->m_bIsPotentialEnforcer, (int) a->m_bIsDynamicEnforcer, (int) a->m_bActiveSentry, a->m_rOutfit.m_pInterfaceRef ? (int) a->m_rOutfit.m_pInterfaceRef->m_eActorType : -1);
            Log(l);
            continue;
        }
        if (c == "scatter") { Scatter(); continue; }
        if (c.starts_with("start ")) { // start <map> <n>: load that level at the n-th place in its list
            char s_Name[32] = "";
            int n = 0;
            std::sscanf(c.c_str(), "start %31s %d", s_Name, &n);
            for (const Start& s : kStarts)
                if (std::strcmp(s.map, s_Name) == 0 && n-- == 0) { m_LoadMap = s_Name; m_LoadStart = &s; }
            continue;
        }
        if (c == "items") {
            const auto& s_Items = WorldItems();
            size_t s_Owned = 0, s_Typed = 0;
            for (const auto& r : s_Items) {
                auto* it = r.m_entityRef.QueryInterface<ZHM5Item>();
                if (!it || !it->m_pItemConfigDescriptor) continue;
                ++s_Typed;
                s_Owned += static_cast<bool>(it->m_pOwner);
                const auto* sp = r.m_entityRef.QueryInterface<ZSpatialEntity>();
                if (!sp) continue;
                const auto* s_Model = it->m_rGeomentity ? static_cast<const ZSpatialEntity*>(it->m_rGeomentity.m_pInterfaceRef) : sp;
                const SMatrix t = s_Model->GetObjectToWorldMatrix();
                const float dx = t.Trans.x - m.Trans.x, dy = t.Trans.y - m.Trans.y, dz = t.Trans.z - m.Trans.z;
                const bool s_Mine = it->m_pOwner == s_Hitman.m_entityRef;
                if (!s_Mine && dx * dx + dy * dy + dz * dz > 16.f) continue;
                const auto* g = it->m_rGeomentity ? static_cast<const ZSpatialEntity*>(it->m_rGeomentity.m_pInterfaceRef) : nullptr;
                char l[240];
                std::snprintf(l, sizeof(l), "item %.60s at %.2f %.2f %.2f from me, mine=%d owned=%d visible=%d geom=%d type=%d", it->m_pItemConfigDescriptor->m_sTitle.c_str(),
                    dx, dy, dz, (int) s_Mine, (int) static_cast<bool>(it->m_pOwner), (int) sp->m_bVisible, g ? (int) g->m_bVisible : -1,
                    (int) it->m_pItemConfigDescriptor->m_ItemConfig.m_ItemType);
                Log(l);
            }
            Log("items: " + std::to_string(s_Items.size()) + " listed, " + std::to_string(s_Typed) + " readable, " + std::to_string(s_Owned) + " owned");
            continue;
        }
        ZActor* s_Best = nullptr;
        SMatrix s_BestAt;
        float s_BestDist = 1e30f;
        for (size_t i = 0; i < s_Manager->m_activatedActors.size(); ++i) {
            const auto& r = s_Manager->m_activatedActors[i];
            ZActor* a = r.m_pInterfaceRef;
            const ZSpatialEntity* sp = a ? SpatialOf(r) : nullptr;
            if (!sp || a == m_Proxy.m_pInterfaceRef) continue;
            const bool s_Down = a->IsDead() || a->IsPacified();
            SMatrix t = sp->GetObjectToWorldMatrix();
            ragdoll::Frame b;
            const bool s_Active = s_Down && ragdoll::Read(a, b);
            if (c == "bodies" && s_Down) {
                char l[260];
                std::snprintf(l, sizeof(l), "body %llu %s %s at %.3f %.3f %.3f ragdoll %s %.3f %.3f %.3f dragged=%d hidden=%d", static_cast<unsigned long long>(ActorId(a)),
                    a->m_sActorName.c_str(), a->IsDead() ? "dead" : "out", t.Trans.x, t.Trans.y, t.Trans.z, s_Active ? "on" : "off",
                    s_Active ? b.parts[0].pos[0] : 0, s_Active ? b.parts[0].pos[1] : 0, s_Active ? b.parts[0].pos[2] : 0, (int) a->m_bIsBeingDragged, (int) a->m_bBodyHidden);
                Log(l);
            }
            const bool s_Fits = c == "body" || c == "hide" ? s_Down && !a->m_bBodyHidden : c == "wake" ? a->IsPacified() : a->IsAlive() && !a->IsPacified() && !a->m_bContractTarget;
            const float dx = t.Trans.x - m.Trans.x, dy = t.Trans.y - m.Trans.y, dz = t.Trans.z - m.Trans.z, d = dx * dx + dy * dy + dz * dz;
            if (s_Fits && d < s_BestDist) { s_BestDist = d; s_Best = a; s_BestAt = t; }
        }
        if (!s_Best) continue;
        TEntityRef<IItem> s_Item;
        TEntityRef<ZSetpieceEntity> s_SetPiece;
        if (c == "kill") Functions::ZActor_KillActor->Call(s_Best, s_Item, s_SetPiece, EDamageEvent::eDE_UNDEFINED, EDeathBehavior::eDB_IMPACT_ANIM);
        else if (c == "ko") ragdoll::TakeDown(s_Best, EDeathType::eDT_PACIFY, EDeathContext::eDC_MURDER);
        else if (c == "wake") Functions::ZActor_ReviveActor->Call(s_Best);
        else if (c == "hide") s_Best->m_bBodyHidden = true; // as if put into a container
        else if (c == "body") { s_BestAt.Trans.x += 0.6f; m.Trans = s_BestAt.Trans; s_Mine->SetObjectToWorldMatrixFromEditor(m); }
        if (c != "bodies") Log("  on '" + std::string(s_Best->m_sActorName.c_str()) + "'");
    }
}

void Versus::HandleHotkeys() {
    if (!m_Debug) return;
    RunDebugCommands();
    const bool s_F7 = (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
    const bool s_F8 = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
    if (s_F7 && !m_F7Down) DebugKillProxy();
    if (s_F8 && !m_F8Down) {
        PlayerState s_State;
        FillLocalState(s_State);
        Log("debug: local pos (" + std::to_string(s_State.matrix[12]) + ", " + std::to_string(s_State.matrix[13]) + ", " +
            std::to_string(s_State.matrix[14]) + ") outfit " + Hex(s_State.outfit, 16) + " charset " +
            std::to_string(s_State.charset) + " variation " + std::to_string(s_State.variation));
    }
    const bool s_F9 = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
    if (s_F9 && !m_F9Down) DebugDisguise();
    m_F9Down = s_F9;
    const bool s_F6 = (GetAsyncKeyState(VK_F6) & 0x8000) != 0;
    if (s_F6 && !m_F6Down) DebugKillNpc();
    m_F6Down = s_F6;
    m_F7Down = s_F7;
    m_F8Down = s_F8;
}

// The engine moves NPCs after our main update; put driven characters back at both ends of the frame.
void Versus::Reapply(int p_Slot) {
    if (!m_InScene || !IsInScene()) return;
    if (m_Debug) {
        const ZSpatialEntity* s_Spatial = SpatialOf(m_Proxy);
        std::scoped_lock s_Lock(m_MarkerMutex);
        m_MarkerShown = s_Spatial != nullptr;
        if (s_Spatial) m_Marker = s_Spatial->GetObjectToWorldMatrix();
    }
    const auto [s_Mean, s_Max] = m_NpcSync.Reapply();
    float s_Proxy = 0;
    if (m_ProxyDriven && m_Proxy && m_Proxy.m_pInterfaceRef->IsAlive() && !m_Proxy.m_pInterfaceRef->IsPacified()) {
        if (ZSpatialEntity* sp = SpatialOf(m_Proxy)) {
            const SMatrix m = sp->GetObjectToWorldMatrix();
            s_Proxy = std::hypot(m.Trans.x - m_ProxyMatrix.Trans.x, m.Trans.y - m_ProxyMatrix.Trans.y, m.Trans.z - m_ProxyMatrix.Trans.z);
            sp->SetObjectToWorldMatrixFromEditor(m_ProxyMatrix);
        }
    }
    if (m_HeldApplied) {
        const auto s_Me = SDK()->GetLocalPlayer();
        if (ZSpatialEntity* sp = s_Me ? s_Me.m_entityRef.QueryInterface<ZSpatialEntity>() : nullptr) sp->SetObjectToWorldMatrixFromEditor(m_HeldMatrix);
    }
    m_Stray[p_Slot][0] = std::max(m_Stray[p_Slot][0], s_Mean);
    m_Stray[p_Slot][1] = std::max(m_Stray[p_Slot][1], s_Max);
    m_Stray[p_Slot][2] = std::max(m_Stray[p_Slot][2], s_Proxy);
}

void Versus::OnEarlyUpdate(const SGameUpdateEvent&) { Reapply(0); }
void Versus::OnLateUpdate(const SGameUpdateEvent&) { Reapply(1); }

void Versus::OnFrameUpdate(const SGameUpdateEvent&) {
    m_ProxyDriven = false;
    const bool s_InScene = IsInScene();
    if (s_InScene != m_InScene) {
        m_InScene = s_InScene;
        ResetRound();
        Log(s_InScene ? "entered scene" : "left scene");
        if (s_InScene && InMatch() && IsMatchLevel()) m_Net.SendReady();
    }
    if (!s_InScene) return;

    if (!m_PoseHooked) {
        std::string s_Info;
        m_PoseHooked = pose::Install(SDK()->GetLocalPlayer().m_pInterfaceRef, s_Info);
        if (s_Info != m_PoseInfo) Log("pose: " + (m_PoseInfo = s_Info));
        if (m_PoseHooked) {
            actgate::Install(s_Info);
            Log("npc control: " + s_Info);
            if (!trespass::Install()) Log("trespass function not found; a start may be off limits");
        }
    }

    if (!InMatch() || !IsMatchLevel()) return; // an ordinary game of HITMAN

    HandleHotkeys();
    ApplyHold();

    const auto s_Now = Clock::now();
    if (s_Now - m_LastStateSent >= std::chrono::milliseconds(33)) {
        PlayerState s_State;
        FillLocalState(s_State);
        const ZRepositoryID s_Held = HeldItem();
        ItemId s_Item;
        static_assert(sizeof(s_Held) == sizeof(s_Item));
        std::memcpy(s_Item.data(), &s_Held, sizeof(s_Item));
        const auto s_Key = m_PoseHooked ? pose::KeyOf(SDK()->GetLocalPlayer().m_pInterfaceRef) : nullptr;
        pose::Capture(s_Key, true);
        pose::Pose s_Pose;
        pose::WirePose s_Wire;
        const bool s_HasPose = s_Key && pose::GetCaptured(s_Key, s_Pose);
        if (s_HasPose) pose::Encode(s_Pose, s_Wire);
        m_Net.SendState(s_State, s_HasPose ? &s_Wire : nullptr, s_Item);
        m_LastStateSent = s_Now;
    }

    Peer* s_Peer = CurrentPeer();
    if (!s_Peer || !s_Peer->m_HasState || !(s_Peer->m_State.flags & kFlagInScene)) {
        if (m_PeerInSceneSince >= 0) {
            m_NpcSync.Release();
            m_PeerInSceneSince = -1;
        }
        return;
    }

    if (m_PoseHooked) {
        PlayerState s_Me;
        FillLocalState(s_Me);
        m_NpcSync.Update(Now(), s_Me.matrix + 12, s_Peer->m_State.matrix + 12, m_StandinId, s_Peer->m_State.standin, m_MyId < m_PeerId, m_Net);
    }

    if (m_Proxy && (!m_Proxy.m_pInterfaceRef || !SpatialOf(m_Proxy))) m_Proxy = {};

    // An actor that is neither alive nor dead/pacified has been switched off by the game
    // (e.g. a cutscene extra once gameplay starts). Drop it.
    if (m_Proxy) {
        ZActor* s_A = m_Proxy.m_pInterfaceRef;
        if (!s_A->IsAlive() && !s_A->IsDead() && !s_A->IsPacified()) {
            Log("proxy was switched off by the game; re-acquiring");
            m_RejectedProxies.insert(s_A);
            DropProxy();
            m_AppliedCharset = m_AppliedVariation = -1;
            std::memset(m_AppliedOutfit, 0, sizeof(m_AppliedOutfit));
        }
    }

    // The lower-id player's choice of stand-in counts; follow it when it changes mid-round.
    if (m_Proxy && m_PeerId < m_MyId && s_Peer->m_State.standin && s_Peer->m_State.standin != m_StandinId && !m_Grappling &&
        m_Proxy.m_pInterfaceRef->IsAlive() && !m_Proxy.m_pInterfaceRef->IsPacified()) {
        const auto s_Theirs = m_NpcSync.Find(s_Peer->m_State.standin);
        ZActor* a = s_Theirs.m_pInterfaceRef;
        if (a && a->IsAlive() && !a->IsPacified() && !m_RejectedProxies.contains(a) && SpatialOf(s_Theirs)) {
            DropProxy();
            m_AppliedCharset = m_AppliedVariation = -1;
            std::memset(m_AppliedOutfit, 0, sizeof(m_AppliedOutfit));
            AdoptProxy(s_Theirs, "the other player switched to it");
        }
    }

    // A living proxy must still be one of the game's active, alive actors (cutscene extras get
    // disabled when gameplay starts); otherwise pick a new one.
    if (m_Proxy && !m_Grappling && m_Proxy.m_pInterfaceRef->IsAlive() && !m_Proxy.m_pInterfaceRef->IsPacified()) {
        bool s_Listed = false;
        auto* s_Manager = Globals::ActorManager;
        for (size_t i = 0; s_Manager && i < s_Manager->m_enabledActors.size(); ++i)
            if (s_Manager->m_enabledActors[i].m_pInterfaceRef == m_Proxy.m_pInterfaceRef) s_Listed = true;

        // Did our last teleport stick? If the proxy keeps ending up far from where we put it,
        // something else (a cutscene, a disable) owns it.
        bool s_Stuck = false;
        if (const ZSpatialEntity* s_PS = SpatialOf(m_Proxy); s_PS && s_Listed) {
            const SMatrix m = s_PS->GetObjectToWorldMatrix();
            const float* t = s_Peer->m_State.matrix + 12;
            const float dx = m.Trans.x - t[0], dy = m.Trans.y - t[1], dz = m.Trans.z - t[2];
            if (dx * dx + dy * dy + dz * dz > 25.f) {
                if (m_ProxyOffSince == Clock::time_point {}) m_ProxyOffSince = s_Now;
                s_Stuck = s_Now - m_ProxyOffSince > std::chrono::seconds(1);
            }
            else {
                m_ProxyOffSince = {};
            }
        }

        if (!s_Listed || s_Stuck) {
            Log(std::string("proxy ") + (s_Listed ? "won't follow" : "no longer enabled") + "; re-acquiring");
            m_RejectedProxies.insert(m_Proxy.m_pInterfaceRef);
            m_ProxyOffSince = {};
            DropProxy();
            m_AppliedCharset = m_AppliedVariation = -1;
            std::memset(m_AppliedOutfit, 0, sizeof(m_AppliedOutfit));
        }
    }

    if (!m_Proxy && s_Peer->m_Alive && !m_KillSent && !AcquireProxy()) return;

    static auto s_LastDiag = Clock::time_point {};
    if (s_Now - s_LastDiag > std::chrono::seconds(5)) {
        s_LastDiag = s_Now;
        PlayerState s_Local;
        FillLocalState(s_Local);
        std::string s_ProxyPos = "none";
        if (const ZSpatialEntity* s_PS = SpatialOf(m_Proxy)) {
            const SMatrix m = s_PS->GetObjectToWorldMatrix();
            s_ProxyPos = std::to_string(m.Trans.x) + "," + std::to_string(m.Trans.y) + "," + std::to_string(m.Trans.z);
        }
        const float* p = s_Peer->m_State.matrix;
        Log("diag: me " + std::to_string(s_Local.matrix[12]) + "," + std::to_string(s_Local.matrix[13]) + "," +
            std::to_string(s_Local.matrix[14]) + " | peer " + std::to_string(p[12]) + "," + std::to_string(p[13]) + "," +
            std::to_string(p[14]) + " | proxy " + s_ProxyPos);
        char k[200];
        std::snprintf(k, sizeof(k), "stray (worst, m): first-slot npc %.2f/%.2f standin %.2f | last-slot npc %.2f/%.2f standin %.2f",
            m_Stray[0][0], m_Stray[0][1], m_Stray[0][2], m_Stray[1][0], m_Stray[1][1], m_Stray[1][2]);
        Log(k);
        std::memset(m_Stray, 0, sizeof(m_Stray));
        const auto n = m_NpcSync.GetStats();
        char l[200];
        std::snprintf(l, sizeof(l), "npcs: mine=%d puppets=%d posed=%d error mean=%.3f max=%.3f m, %zu bytes/frame, poses applied=%llu, acts skipped=%llu",
            n.mine, n.puppets, n.posed, n.meanError, n.maxError, n.bytesPerFrame, static_cast<unsigned long long>(pose::AppliedCount()),
            static_cast<unsigned long long>(actgate::SkippedCount()));
        Log(l);
        std::snprintf(l, sizeof(l), "reactions: %d npcs are after me; bodies: %d sent, %d shown, error %.3f m", n.claimed, n.bodiesSent, n.bodiesShown, n.bodyError);
        Log(l);
    }

    // The other player died to something else (a guard, a fall): drop their stand-in too.
    if (m_Proxy && !s_Peer->m_Alive && !m_ProxyKilledBySync && m_Proxy.m_pInterfaceRef->IsAlive()) {
        Log("peer died on their side; killing their stand-in");
        m_ProxyKilledBySync = true;
        ragdoll::TakeDown(m_Proxy.m_pInterfaceRef, EDeathType::eDT_KILL, EDeathContext::eDC_NOT_HERO);
    }

    CheckProxyEliminated();

    // A dead stand-in falls by itself.
    if (m_Proxy && !m_Proxy.m_pInterfaceRef->IsAlive()) {
        pose::ClearPuppet(pose::KeyOf(m_Proxy.m_pInterfaceRef));
        actgate::Hold(m_Proxy.m_pInterfaceRef, false);
    }

    // A takedown is played out by our own game: while 47 has hold of the stand-in, stop imposing the
    // other player's position and moves on it.
    if (m_Proxy && m_Proxy.m_pInterfaceRef->IsAlive()) {
        ZActor* a = m_Proxy.m_pInterfaceRef;
        const bool s_Grappled = IsGrappled(a);
        SetDeafAndBlind(a, true);
        if (s_Grappled != m_Grappling) {
            m_Grappling = s_Grappled;
            Log(s_Grappled ? "takedown started" : "takedown broken off");
            if (s_Grappled) pose::ClearPuppet(pose::KeyOf(a));
            pose::Capture(pose::KeyOf(a), s_Grappled);
            actgate::Hold(a, !s_Grappled);
            m_GrappleSince = Now();
        }
        if (s_Grappled) {
            SendHold();
            // Without mashing, the game would let 47 hold on forever and the other player could never get away.
            if (IsLive() && Now() - m_GrappleSince > 10.0) {
                Log("held for 10 s: that is a takedown");
                m_GrappleSince = Now();
                ragdoll::TakeDown(a, EDeathType::eDT_PACIFY, EDeathContext::eDC_MURDER);
            }
            m_ProxyOffSince = {};
            return;
        }
    }

    WatchStart();
    WatchCamera();

    // Keep a living proxy glued to the other player; leave a dead one where it fell.
    if (m_Proxy && m_Proxy.m_pInterfaceRef->IsAlive() && !m_Proxy.m_pInterfaceRef->IsPacified())
{
        ApplyPeerToProxy(*s_Peer);
        ZRepositoryID s_Item;
        std::memcpy(static_cast<void*>(&s_Item), s_Peer->m_Item.data(), sizeof(s_Item));
        ShowHeldItem(s_Item);
    }
}

void Versus::OnDraw3D(IRenderer* p_Renderer) {
    // Drawing thread: a level may be unloading right now, so never touch game objects here.
    SMatrix m;
    {
        std::scoped_lock s_Lock(m_MarkerMutex);
        if (!m_MarkerShown) return;
        m = m_Marker;
    }
    const SVector3 s_Base(m.Trans.x, m.Trans.y, m.Trans.z);
    const SVector3 s_Top(m.Trans.x, m.Trans.y, m.Trans.z + 2.2f);
    const SVector4 s_Red(1.f, 0.1f, 0.1f, 1.f);
    p_Renderer->DrawLine3D(s_Base, s_Top, s_Red, s_Red);
    p_Renderer->DrawBoxWire3D(SVector3(0.f, 0.f, 1.f), SVector3(0.4f, 0.4f, 1.f), m, s_Red);
}

DEFINE_PLUGIN_DETOUR(Versus, void, OnClearScene, ZEntitySceneContext* th, bool p_FullyUnloadScene) {
    {
        std::scoped_lock s_Lock(m_MarkerMutex);
        m_MarkerShown = false;
    }
    m_InScene = false;
    m_ProxyDriven = false;
    m_Grappling = false;
    m_HeldApplied = false;
    m_HeldUntil = -1;
    m_LiveAt = -1;
    m_ProxyRedressed = false;
    m_Proxy = {};
    m_StandinId = 0;
    pose::ClearAll();
    actgate::Clear();
    m_NpcSync.Reset();
    return HookResult<void>(HookAction::Continue());
}

DEFINE_ZHM_PLUGIN(Versus);
