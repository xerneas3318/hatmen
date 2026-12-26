// What the players carry: a starting loadout, and the opponent's item in the stand-in's hand.

#include "Versus.h"

#include <cstring>

#include "Functions.h"
#include "Globals.h"
#include "Scan.h"

#include <Glacier/ZActor.h>
#include <Glacier/THashMap.h>
#include <Glacier/ZInventory.h>
#include <Glacier/ZObject.h>
#include <Glacier/ZResource.h>
#include <Glacier/ZHitman5.h>
#include <Glacier/ZSpatialEntity.h>
#include <Glacier/ZWorldInventory.h>

namespace {

const char* const kLoadout[] = {
    "73875794-5a86-410e-84a4-1b5b2f7e5a54", // ICA19, silenced
    "1a11a060-358c-4054-98ec-d3491af1d7c6", // fiber wire
    "dda002e9-02b1-4208-82a5-cf059f3c79cf", // coin
};

bool IsItem(const ZDynamicObject& p_Object) {
    const auto* s_Entries = p_Object.As<TArray<SDynamicObjectKeyValuePair>>();
    if (!s_Entries) return false;
    for (const auto& e : *s_Entries)
        if (e.sKey == "ItemType") return true;
    return false;
}

// The repository lists every item in the game. An id from the other player is only used if it is in there.
bool IsKnownItem(const ZRepositoryID& p_Id) {
#ifdef __APPLE__
    const auto s_Find = mac::Engine<const ZDynamicObject* (*)(void*, const ZRepositoryID&)>(kZRepositoryManager_GetPackedData);
    const auto* s_Object = s_Find(mac::Engine<void*>(kRepositoryManager), p_Id);
    return s_Object && IsItem(*s_Object);
#else
    using Repository = THashMap<ZRepositoryID, ZDynamicObject, TDefaultHashMapPolicy<ZRepositoryID>>;
    static TResourcePtr<ZTemplateEntityFactory> s_Resource;
    if (s_Resource.m_nResourceIndex.val == -1)
        Globals::ResourceManager->GetResourcePtr(s_Resource, ResId<"[assembly:/repository/pro.repo].pc_repo">, 0);
    if (s_Resource.GetResourceInfo().status != RESOURCE_STATUS_VALID) return false;
    const auto* s_Repository = static_cast<Repository*>(s_Resource.GetResourceData());
    if (!s_Repository) return false;
    for (const auto& [id, object] : *s_Repository) {
        if (id == p_Id) return IsItem(object);
    }
    return false;
#endif
}

// Takes an item out of the level (0x140defa60 in 3.300.1: unlinks it from m_aItems and frees its entity). The SDK's
// ZWorldInventory_DestroyItem pattern does not match this game version, so calling that does nothing.
bool DestroyItem(const ZEntityRef& p_Item) {
    using Destroy_t = void (*)(ZWorldInventory*, TEntityRef<IItemBase>*);
#ifdef __APPLE__
    const auto s_Destroy = mac::Engine<Destroy_t>(kZWorldInventory_DestroyItem);
#else
    static const auto s_Destroy = reinterpret_cast<Destroy_t>(scan::FindPattern(
        "48 8B C4 41 54 48 83 EC ?? 48 89 58 18 4C 8B E2 4C 89 68 D8 4C 8B E9 48 8B 4A 08"));
#endif
    TEntityRef<IItemBase> s_Item(p_Item); // the engine clears it
    if (!s_Destroy || !s_Item.m_pInterfaceRef) return false;
    s_Destroy(Globals::WorldInventory, &s_Item);
    return true;
}

} // namespace

// Every item in the level. In 3.300.1 the inventory's fields sit 0x40 further than the SDK says (m_aItems is at +0x70).
const TArray<TEntityRef<IItemBase>>& Versus::WorldItems() {
    return *reinterpret_cast<const TArray<TEntityRef<IItemBase>>*>(reinterpret_cast<const char*>(Globals::WorldInventory) + 0x70);
}

// A level started from the Versus menu skips the planning screen, so 47 arrives empty-handed.
void Versus::GiveLoadout() {
    const auto s_Hitman = SDK()->GetLocalPlayer();
    if (!s_Hitman || !Globals::WorldInventory) return;
    for (const auto& r : WorldItems())
        if (auto* it = r.m_entityRef.QueryInterface<ZHM5Item>(); it && it->m_pOwner == s_Hitman.m_entityRef) return; // has his own
    auto* s_Character = s_Hitman.m_pInterfaceRef->m_pCharacter.m_pInterfaceRef;
    auto* s_Container = s_Character ? s_Character->m_rSubcontrollerContainer.m_pInterfaceRef : nullptr;
    if (!s_Container || s_Container->m_aReferencedControllers.size() < 7) return Log("no inventory to put a loadout in");
    auto* s_Inventory = static_cast<ZCharacterSubcontrollerInventory*>(s_Container->m_aReferencedControllers[6].m_pInterfaceRef);
    for (const char* s_Item : kLoadout) {
        const ZRepositoryID id { ZString(std::string_view(s_Item)) }; // not a global: that would need the engine before it has started
        if (!IsKnownItem(id)) {
            Log(std::string("loadout: no such item ") + id.ToString().c_str());
            continue;
        }
        Functions::ZCharacterSubcontrollerInventory_CreateItem->Call(s_Inventory, id, "", {},
            ZCharacterSubcontrollerInventory::ECreateItemType::ECIT_ContractItem);
        Log(std::string("loadout: ") + id.ToString().c_str());
    }
}

ZRepositoryID Versus::HeldItem() {
    const auto s_Hitman = SDK()->GetLocalPlayer();
    const auto* s_Me = s_Hitman ? s_Hitman.m_entityRef.QueryInterface<ZSpatialEntity>() : nullptr;
    if (!s_Me || !Globals::WorldInventory) return {};
    for (const auto& r : WorldItems()) {
        auto* it = r.m_entityRef.QueryInterface<ZHM5Item>();
        if (!it || !it->m_pItemConfigDescriptor || it->m_pOwner != s_Hitman.m_entityRef) continue;
        const auto* sp = it->m_rGeomentity ? static_cast<const ZSpatialEntity*>(it->m_rGeomentity.m_pInterfaceRef) : nullptr;
        if (sp && sp->m_bVisible) return it->m_pItemConfigDescriptor->m_ItemID;
    }
    return {};
}

void Versus::RemoveShownItem() {
    if (m_ShownItem && m_Proxy) {
        static_cast<IActor*>(m_Proxy.m_pInterfaceRef)->ReleaseItem(m_ShownItem, false);
        if (!DestroyItem(m_ShownItem.m_entityRef)) Log("could not remove the opponent's item");
    }
    m_ShownItem = {};
    m_ShownId = ZRepositoryID {};
    m_ShownTicket = 0;
}

void Versus::ShowHeldItem(const ZRepositoryID& p_Id) {
    if (p_Id == m_ShownId || !m_Proxy || !m_Proxy.m_pInterfaceRef->m_pInventoryHandler) return;
    RemoveShownItem();
    m_ShownId = p_Id;
    if (p_Id == ZRepositoryID {} || !IsKnownItem(p_Id)) return; // nothing, or nothing this game knows

    ZEntityRef s_Actor = m_Proxy.m_entityRef;
    const uint64_t s_Entity = Functions::ZEntityManager_GenerateDynamicObjectID->Call(
        Globals::EntityManager, s_Actor, EDynamicEntityType::eDET_CharacterInventoryItem, 0);
    // The engine copies the callback with movaps, so it must sit on a 16-byte boundary. Passing it by value does not
    // guarantee that (it crashed), so hand over a pointer to an aligned copy, which is what the ABI does anyway.
    using Callback = ZDelegate<void(uint32_t, TEntityRef<IItemBase>)>;
    using Request_t = uint32_t (*)(ZWorldInventory*, const ZRepositoryID&, const Callback*, uint64_t, bool, ZEntityRef&, ZEntityRef&);
    alignas(16) const ZMemberDelegate<Versus, void(uint32_t, TEntityRef<IItemBase>)> s_Ready(this, &Versus::OnShownItemReady);
    if (!Functions::ZWorldInventory_RequestNewItem->Exists()) return;
    const auto s_Request = *reinterpret_cast<const Request_t*>(Functions::ZWorldInventory_RequestNewItem); // its only field
    ZEntityRef s_NoParent;
    m_ShownTicket = s_Request(Globals::WorldInventory, p_Id, &s_Ready, s_Entity, false, s_NoParent, s_Actor);
}

void Versus::OnShownItemReady(uint32_t p_Ticket, TEntityRef<IItemBase> p_Item) {
    if (!p_Item) return;
    const auto* s_New = p_Item.m_entityRef.QueryInterface<ZHM5Item>();
    if (!m_Proxy || !s_New || !s_New->m_pItemConfigDescriptor || !(s_New->m_pItemConfigDescriptor->m_ItemID == m_ShownId)) {
        // put away or swapped for something else while it was loading
        DestroyItem(p_Item.m_entityRef);
        return;
    }
    m_ShownItem = TEntityRef<IItem>(p_Item.m_entityRef);
    const bool s_Ok = Functions::ZActorInventoryHandler_ItemPickup->Call(m_Proxy.m_pInterfaceRef->m_pInventoryHandler, m_ShownItem,
        EAttachLocation::eALRightHand, EGameTension::EGT_Undefined, false, false, true);
    auto* it = p_Item.m_entityRef.QueryInterface<ZHM5Item>();
    Log(std::string("opponent holds ") + (it && it->m_pItemConfigDescriptor ? it->m_pItemConfigDescriptor->m_sTitle.c_str() : "?") + (s_Ok ? "" : " (attaching failed)"));
}
