// The Versus menu: connect to a server or host one, open or join a match, pick the map, start.
// The window is drawn on the render thread; everything it triggers runs on the game thread via Do().

#include "Versus.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <imgui.h>

#include "Globals.h"
#include "Host.h"
#include "Maps.h"

#include <Glacier/SGameUpdateEvent.h>
#include <Glacier/ZApplicationEngineWin32.h>
#include <Glacier/ZContract.h>
#include <Glacier/ZGameContext.h>
#include <Glacier/ZGameLoopManager.h>
#include <Glacier/ZHitman5.h>
#include <Glacier/ZModule.h>
#include <Glacier/ZScene.h>
#include <Glacier/ZSpatialEntity.h>

using namespace versus;
using Clock = std::chrono::steady_clock;

namespace {

constexpr int kMenuKey = VK_F5;
#ifdef __APPLE__
#define VERSUS_KEY "fn + F5"
#define VERSUS_COMPUTER "Mac"
#else
#define VERSUS_KEY "F5"
#define VERSUS_COMPUTER "PC"
#endif

void Copy(char* p_To, size_t p_Size, const char* p_From) { std::snprintf(p_To, p_Size, "%s", p_From); }

bool SameText(const char* a, const char* b) { return _stricmp(a, b) == 0; }

ZEntitySceneContext* SceneContext() {
    return Globals::Hitman5Module ? Globals::Hitman5Module->m_pEntitySceneContext : nullptr;
}

} // namespace

void Versus::Do(std::function<void()> p_Action) {
    std::scoped_lock s_Lock(m_LobbyMutex);
    m_Actions.push_back(std::move(p_Action));
}

void Versus::LoadMenuSettings() {
    Copy(m_NameInput, sizeof(m_NameInput), GetSetting("player", "name", "Agent").c_str());
    Copy(m_AddressInput, sizeof(m_AddressInput), GetSetting("server", "host", "127.0.0.1").c_str());
    m_Port = static_cast<uint16_t>(GetSettingInt("server", "port", 7777));
    const std::string s_Map = GetSetting("server", "map", "paris").c_str();
    for (int i = 0; i < static_cast<int>(std::size(kMaps)); ++i)
        if (s_Map == kMaps[i].key) m_MapChoice = i;
    m_AutoMap = GetSetting("debug", "auto", "").c_str();
    if (!m_AutoMap.empty()) Connect();
}

// "host" or "host:port"
void Versus::Connect() {
    std::string s_Host = m_AddressInput;
    uint16_t s_Port = m_Port;
    if (const auto c = s_Host.find(':'); c != std::string::npos) {
        const int p = std::atoi(s_Host.c_str() + c + 1);
        if (p > 0 && p < 65536) s_Port = static_cast<uint16_t>(p);
        s_Host.resize(c);
    }
    if (s_Host.empty()) return;
    SetSetting("player", "name", m_NameInput);
    SetSetting("server", "host", m_AddressInput);
    LeaveMatch();
    Log("connecting to " + s_Host + ":" + std::to_string(s_Port));
    m_Net.Start(s_Host, s_Port, m_NameInput);
}

void Versus::HostHere() {
    const int s_Result = m_Hosting ? 0 : versus_host_start(m_Port);
    m_Hosting = s_Result == 0;
    m_HostFailed = s_Result != 0;
    Log(m_Hosting ? "hosting on port " + std::to_string(m_Port) : "could not host (" + std::to_string(s_Result) + ")");
    if (!m_Hosting) return;
    SetSetting("player", "name", m_NameInput);
    LeaveMatch();
    m_Net.Start("127.0.0.1", m_Port, m_NameInput);
}

// Forget the match and hand every character back to the game.
void Versus::LeaveMatch() {
    ReleaseFromHold();
    if (m_InScene) {
        DropProxy();
        m_NpcSync.Release();
    }
    m_Peers.clear();
    m_PeerId = 0;
    m_PeerBuffer.Clear();
    m_PeerClock.Reset();
    m_PeerInSceneSince = -1;
    m_LiveAt = -1;
    m_KillSent = m_ProxyKilledBySync = false;
    m_AppliedCharset = m_AppliedVariation = -1;
    std::memset(m_AppliedOutfit, 0, sizeof(m_AppliedOutfit));
    std::scoped_lock s_Lock(m_LobbyMutex);
    m_Lobby = {};
}

bool Versus::InMatch() {
    std::scoped_lock s_Lock(m_LobbyMutex);
    return m_Lobby.room.id != 0;
}

// Is the level we're in the one this match is played on?
bool Versus::IsMatchLevel() {
    const auto* s_Context = SceneContext();
    std::scoped_lock s_Lock(m_LobbyMutex);
    const Map* s_Map = FindMap(m_Lobby.room.map.c_str());
    return s_Context && s_Map && m_Lobby.room.playing && SameText(s_Context->m_SceneInitParameters.m_SceneResource.c_str(), s_Map->scene);
}

void Versus::LoadLevel(const std::string& p_Map, const Start* p_Start) {
    const Map* s_Map = FindMap(p_Map.c_str());
    auto* s_Context = SceneContext();
    if (!s_Map || !s_Context) {
        Log("can't load map '" + p_Map + "'");
        return;
    }
    Log("loading " + std::string(s_Map->name) + (p_Start ? std::string(", starting at: ") + p_Start->name : ""));
    // As the game's own planning does: when the level starts, the ZHeroSpawn with this id places 47, and he wears the disguise.
    if (Globals::ContractsManager) {
        auto s_Id = [](const char* p_Text) { return p_Text ? ZRepositoryID { ZString(std::string_view(p_Text)) } : ZRepositoryID {}; };
        auto& s_Contract = Globals::ContractsManager->m_contractContext;
        s_Contract.m_EnabledEntranceId = s_Id(p_Start ? p_Start->id : nullptr);
        s_Contract.m_StartupDisguiseId = s_Id(p_Start ? p_Start->outfit : nullptr);
    }
    SSceneInitParameters s_Parameters {};
    s_Parameters.m_SceneResource = ZString::AllocateFromCStr(s_Map->scene);
    s_Parameters.m_bStartGame = true;
    s_Parameters.m_Unk0 = true;
    s_Parameters.m_Type = "mission";
    // Queues the level; the engine then stops, unloads, loads and starts on its own schedule, as it
    // does when a mission is started from the menu. (Calling LoadScene directly crashes.)
    static_cast<IGameContext*>(Globals::GameContext)->SetPendingTransition(reinterpret_cast<const ZSceneData&>(s_Parameters));
}

// Is some scene (a level or the main menu) fully loaded and running?
bool Versus::IsSceneRunning() const {
    auto* s_Context = SceneContext();
    return s_Context && s_Context->m_pScene && s_Context->m_LoadingStage == ESceneLoadingStage::eLoading_ScenePlaying
#ifndef __APPLE__
        && Globals::ApplicationEngineWin32 && *Globals::ApplicationEngineWin32 && (*Globals::ApplicationEngineWin32)->m_bSceneLoaded
#endif
        ;
}

// Runs every frame, also in menus and while paused.
void Versus::OnAlwaysUpdate(const SGameUpdateEvent&) {
    std::vector<std::function<void()>> s_Actions;
    {
        std::scoped_lock s_Lock(m_LobbyMutex);
        s_Actions.swap(m_Actions);
    }
    for (const auto& a : s_Actions) a();
    for (const auto& s_Msg : m_Net.Poll()) HandleMessage(s_Msg);

    if (!m_AutoMap.empty() && m_MyId) { // unattended testing
        static double s_Last = -1e9;
        std::unique_lock s_Lock(m_LobbyMutex);
        const Lobby s_Lobby = m_Lobby;
        s_Lock.unlock();
        if (Now() - s_Last > 2.0) {
            s_Last = Now();
            if (s_Lobby.room.id == 0) {
                const auto r = std::ranges::find_if(s_Lobby.rooms, [](const RoomInfo& x) { return x.players < x.max; });
                if (r != s_Lobby.rooms.end()) m_Net.SendJoin(r->id);
                else m_Net.SendCreate(m_AutoMap);
            }
            else if (!s_Lobby.room.playing && s_Lobby.room.host == m_MyId && s_Lobby.room.players.size() >= 2) m_Net.SendStart();
        }
    }

    if (m_Debug) {
        static int s_Stage = -2;
        const auto* c = SceneContext();
        const int s_Now = c ? static_cast<int>(c->m_LoadingStage) : -1;
        if (s_Now != s_Stage) Log("loading stage " + std::to_string(s_Stage = s_Now) + (c ? std::string(" ") + c->m_SceneInitParameters.m_SceneResource.c_str() : ""));
    }
    if (!m_LoadMap.empty() && IsSceneRunning()) {
        const std::string s_Map = std::exchange(m_LoadMap, {});
        SetMenuOpen(false);
        LoadLevel(s_Map, m_LoadStart);
    }
}

void Versus::SetMenuOpen(bool p_Open) {
    if (m_MenuOpen == p_Open) return;
    m_MenuOpen = p_Open;
    if (p_Open) SDK()->RequestUIFocus();
    else SDK()->ReleaseUIFocus();
}

void Versus::OnDrawMenu() { // the SDK's own menu bar
    if (ImGui::Button("VERSUS")) m_MenuOpen = !m_MenuOpen;
}

void Versus::OnDrawUI(bool p_HasFocus) {
    const bool s_Key = (GetAsyncKeyState(kMenuKey) & 0x8000) != 0;
    if (s_Key && !m_MenuKeyDown) {
        SetMenuOpen(!m_MenuOpen);
        if (m_MenuOpen && !m_Net.IsRunning()) Do([this] { Connect(); });
    }
    m_MenuKeyDown = s_Key;

    if (m_MenuOpen) DrawMenuWindow();
    else DrawStatus();
    DrawBanner();
}

void Versus::DrawMenuWindow() {
    Lobby s_Lobby;
    {
        std::scoped_lock s_Lock(m_LobbyMutex);
        s_Lobby = m_Lobby;
    }
    const uint32_t s_Me = m_MyId;
    const ImVec2 s_Screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(s_Screen.x * 0.5f, s_Screen.y * 0.45f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(620, 0), ImVec2(620, s_Screen.y)); // as tall as its contents
    bool s_Open = true;
    if (ImGui::Begin("VERSUS###VersusMenu", &s_Open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize)) {
        auto s_MapPicker = [&](int& p_Choice) {
            bool s_Changed = false;
            if (ImGui::BeginCombo("Map", kMaps[p_Choice].name)) {
                for (int i = 0; i < static_cast<int>(std::size(kMaps)); ++i)
                    if (ImGui::Selectable(kMaps[i].name, i == p_Choice)) {
                        p_Choice = i;
                        s_Changed = true;
                    }
                ImGui::EndCombo();
            }
            return s_Changed;
        };
        auto s_MapName = [](const std::string& p_Key) {
            const Map* m = FindMap(p_Key.c_str());
            return m ? m->name : p_Key.c_str();
        };

        if (s_Lobby.room.id) {
            // In a match.
            const RoomState& r = s_Lobby.room;
            const bool s_Host = r.host == s_Me;
            ImGui::SeparatorText("Match");
            for (const auto& p : r.players)
                ImGui::BulletText("%s%s%s%s", p.name.c_str(), p.id == s_Me ? " (you)" : "", p.id == r.host ? "  - host" : "",
                    !r.playing ? "" : p.inLevel ? "  - in the level" : "  - loading");
            if (r.players.size() < 2) ImGui::TextDisabled("Waiting for an opponent to join...");
            ImGui::Spacing();
            if (s_Host) {
                int s_Choice = 0;
                for (int i = 0; i < static_cast<int>(std::size(kMaps)); ++i)
                    if (r.map == kMaps[i].key) s_Choice = i;
                if (s_MapPicker(s_Choice)) Do([this, k = std::string(kMaps[s_Choice].key)] { m_Net.SendSetMap(k); });
                ImGui::Spacing();
                ImGui::BeginDisabled(r.players.size() < 2);
                if (ImGui::Button(r.playing ? "Start a new round" : "Start", ImVec2(180, 34))) Do([this] { m_Net.SendStart(); });
                ImGui::EndDisabled();
                ImGui::SameLine();
            }
            else {
                ImGui::Text("Map: %s", s_MapName(r.map));
                ImGui::TextDisabled("The host starts the match.");
                ImGui::Spacing();
            }
            if (ImGui::Button("Leave match", ImVec2(140, 34))) Do([this] { m_Net.SendLeave(); });
            if (m_Hosting) ImGui::TextDisabled("You're hosting: others connect to this " VERSUS_COMPUTER "'s address, port %d.", m_Port);
        }
        else if (m_Net.IsConnected() && s_Me) {
            // Choosing a match.
            ImGui::SeparatorText("Open matches");
            if (s_Lobby.rooms.empty()) ImGui::TextDisabled("None yet. Create one below.");
            else if (ImGui::BeginTable("##rooms", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                for (const auto& r : s_Lobby.rooms) {
                    ImGui::PushID(static_cast<int>(r.id));
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::Text("%s's match", r.host.c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(s_MapName(r.map));
                    ImGui::TableNextColumn();
                    ImGui::Text("%d/%d%s", r.players, r.max, r.playing ? " playing" : "");
                    ImGui::TableNextColumn();
                    ImGui::BeginDisabled(r.players >= r.max);
                    if (ImGui::Button(r.players >= r.max ? "Full" : "Join")) Do([this, id = r.id] { m_Net.SendJoin(id); });
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::Spacing();
            ImGui::SeparatorText("New match");
            s_MapPicker(m_MapChoice);
            if (ImGui::Button("Create match", ImVec2(180, 34)))
                Do([this, k = std::string(kMaps[m_MapChoice].key)] {
                    SetSetting("server", "map", ZString::AllocateFromCStr(k.c_str()));
                    m_Net.SendCreate(k);
                });
        }

        if (!s_Lobby.room.id) {
            ImGui::Spacing();
            ImGui::SeparatorText("Connection");
            ImGui::InputText("Your name", m_NameInput, sizeof(m_NameInput));
            ImGui::InputText("Server", m_AddressInput, sizeof(m_AddressInput));
            if (ImGui::Button("Connect")) Do([this] { Connect(); });
            ImGui::SameLine();
            ImGui::TextUnformatted("or");
            ImGui::SameLine();
            if (ImGui::Button("Host on this " VERSUS_COMPUTER)) Do([this] { HostHere(); });
            if (m_HostFailed) ImGui::TextColored(ImVec4(1, 0.4f, 0.3f, 1), "Couldn't host: port %d is already in use.", m_Port);
            if (m_Net.IsConnected()) ImGui::TextDisabled(m_Hosting ? "Hosting on this " VERSUS_COMPUTER ", port %d." : "Connected.", m_Port);
            else if (m_Net.Failures() > 0) ImGui::TextColored(ImVec4(1, 0.4f, 0.3f, 1), "Can't connect. Check the address, and that both have the same mod version.");
            else if (m_Net.IsRunning()) ImGui::TextDisabled("Connecting...");
        }
        ImGui::Spacing();
        ImGui::TextDisabled(VERSUS_KEY " closes this window.");
    }
    ImGui::End();
    if (!s_Open) SetMenuOpen(false);
}

void Versus::DrawStatus() {
    RoomState s_Room;
    {
        std::scoped_lock s_Lock(m_LobbyMutex);
        s_Room = m_Lobby.room;
    }
    if (!s_Room.id && m_InScene) return; // ordinary game: stay out of the way

    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - 20, 80), ImGuiCond_Always, ImVec2(1.f, 0.f));
    ImGui::SetNextWindowBgAlpha(0.45f);
    const ImGuiWindowFlags s_Flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##VersusStatus", nullptr, s_Flags)) {
        if (!s_Room.id) ImGui::TextUnformatted("Press " VERSUS_KEY " for VERSUS");
        else {
            const uint32_t s_Me = m_MyId;
            const auto o = std::ranges::find_if(s_Room.players, [&](const auto& p) { return p.id != s_Me; });
            if (o == s_Room.players.end()) ImGui::TextUnformatted("VERSUS  waiting for an opponent");
            else ImGui::Text("VERSUS  %s%s", o->name.c_str(), !s_Room.playing ? "" : o->inLevel ? "" : "  (loading)");
            ImGui::TextDisabled(VERSUS_KEY ": match menu");
        }
    }
    ImGui::End();
}

void Versus::DrawBanner() {
    char s_Text[96] = "";
    ImVec4 s_Color(1, 1, 1, 1);
    const double s_Left = m_LiveAt - Now();
    if (Now() < m_HeldUntil) {
        std::snprintf(s_Text, sizeof(s_Text), "SOMEONE HAS YOU!");
        s_Color = ImVec4(1, 0.25f, 0.2f, 1);
        // Red closing in from the screen's edges.
        const ImVec2 z = ImGui::GetIO().DisplaySize;
        const float a = 0.45f + 0.15f * std::sin(static_cast<float>(Now()) * 7.f), w = z.x * 0.16f, h = z.y * 0.2f;
        const ImU32 r = ImGui::GetColorU32(ImVec4(0.6f, 0, 0, a)), n = ImGui::GetColorU32(ImVec4(0.6f, 0, 0, 0));
        ImDrawList* d = ImGui::GetBackgroundDrawList();
        d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(w, z.y), r, n, n, r);
        d->AddRectFilledMultiColor(ImVec2(z.x - w, 0), z, n, r, r, n);
        d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(z.x, h), r, r, n, n);
        d->AddRectFilledMultiColor(ImVec2(0, z.y - h), z, n, n, r, r);
    }
    else if (m_LiveAt > 0 && s_Left > 0) std::snprintf(s_Text, sizeof(s_Text), "THE HUNT BEGINS IN %d", static_cast<int>(std::ceil(s_Left)));
    else if (m_LiveAt > 0 && s_Left > -2) std::snprintf(s_Text, sizeof(s_Text), "FIND THEM");
    else if (!m_Banner.empty() && Clock::now() < m_BannerUntil) std::snprintf(s_Text, sizeof(s_Text), "%s", m_Banner.c_str());
    if (!s_Text[0]) return;

    const ImVec2 s_Size = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(s_Size.x * 0.5f, s_Size.y * 0.3f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.7f);
    const ImGuiWindowFlags s_Flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##VersusBanner", nullptr, s_Flags)) {
        ImGui::SetWindowFontScale(2.5f);
        ImGui::TextColored(s_Color, "%s", s_Text);
    }
    ImGui::End();
}
