#pragma once

// Every level's own starting locations, as offered in the game's mission planning: the ids of its ZHeroSpawn entities
// and the disguise that comes with each. Both players must have the same list in the same order (see PickStart).

#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace versus {

struct Start {
    const char* map; // Map::key
    const char* id;
    const char* outfit; // nullptr = his suit
    const char* name; // for the log
};

inline constexpr Start kStarts[] = {
    { "paris", "74062d4a-3386-44b8-83e0-1d0348e5976f", nullptr, "palace garden" },
    { "paris", "67aec874-287f-4c82-9e01-3dbd7683faac", nullptr, "barge" },
    { "paris", "3bdb62b5-15ef-4eb6-94b1-7f2e0cdf1d31", nullptr, "attic" },
    { "paris", "aa4cdd0b-8fcf-4160-a049-c15a19c82af1", "2018db77-aa8a-4bf9-9afb-56bdaa161156", "basement kitchen" },
    { "paris", "c6765d3e-4031-4778-a5c5-a6d875131ea4", "26ae3261-2a1d-49b2-8cab-d626d0887836", "locker room" },
    { "paris", "943b8f1f-10c4-4dbf-a67e-25ed343290f5", "28d1aef1-45ba-4e8d-9bca-7cd8b4e5b4f8", "auction" },
    { "paris", "be610298-cbe8-47ce-9e90-951d2aae6f39", "69aac6db-461e-43af-89bc-2c27e50d430f", "AV crew" },
    { "paris", "04834714-406b-444e-b0d8-2f1054c1f8b5", "96e32a7a-129a-4dd6-9b5b-3000a58f2a0f", "dressing room" },
    { "paris", "d76ae2ee-05ea-4f2b-a9c7-62efa6422628", nullptr, "usual start" },
    { "sapienza", "249659f3-8989-4ffc-b727-4902e954605f", "d788ff58-8a7a-4a85-acdd-c0e5693525f0", "mansion garden" },
    { "sapienza", "8fd339e1-ea06-4aee-bd65-0c89b34e4e7e", "fd56a934-f402-4b52-bdca-8bbc737400ff", "lemon garden" },
    { "sapienza", "1021798e-cec1-4b43-ba33-69b7d53da867", "10601c6b-1f65-44ed-92a1-bf843f023d3f", "mansion kitchen" },
    { "sapienza", "a73d92c4-cd4b-4bd2-9485-943aa613a79c", nullptr, "usual start" },
    { "sapienza", "495222ec-e8c9-416a-a41f-4bdfc3e6b80e", "2894c92d-b780-412f-a48f-5c5ddf0dafc8", "biolab" },
    { "sapienza", "c113315d-ffcc-4878-9e70-bb35aadf0211", nullptr, "apartment" },
    { "sapienza", "1c386bb9-aead-42c0-b604-ad560056ddf4", nullptr, "church morgue" },
    { "sapienza", "4970aae5-e4c1-4d5c-a66a-0fc06616211b", nullptr, "cafe tower" },
    { "sapienza", "c27f76ca-ed71-4b2d-9b9d-693875df830c", nullptr, "harbour" },
    { "sapienza", "a72bd197-f996-4e3b-b494-11f62296a2b3", nullptr, "ruins" },
    { "marrakesh", "52598840-4d4d-46de-9446-5f9c64760105", "6348cc33-665f-4470-80b4-a0ad836df702", "shisha cafe" },
    { "marrakesh", "de8c6844-9d28-4cfc-a165-baa3373ae811", "eb48ed16-195a-4de1-bae6-d7e7ec92046c", "sniper roof" },
    { "marrakesh", "80b8188c-1783-413a-aff6-516c0ab27ffc", nullptr, "lampstore roof" },
    { "marrakesh", "565614ab-213e-4277-8429-950267941d5e", "98b1c1f6-2634-4c29-b9e6-fa8d7633100a", "snail vendor" },
    { "marrakesh", "f8aeef13-b522-4351-bc80-810159e629af", nullptr, "school alley" },
    { "marrakesh", "66ff5ba4-8ebc-4526-8e05-cdb8a055a4c8", "e5bb3c6b-2fcd-4e36-a30d-03955cb05088", "school dormitory" },
    { "marrakesh", "70f9c93c-57fa-4d61-9cb8-6fcaa0651b0e", "1b87edd3-fb1e-4adf-9463-efcb380cbd6b", "consulate cleaning trolley" },
    { "marrakesh", "035838e6-a288-4d1a-a1ae-fba484a7c545", nullptr, "consulate basement" },
    { "marrakesh", "6d84301a-5780-41db-8c6d-479b471c03bb", nullptr, "usual start" },
    { "bangkok", "3aa4388f-6f87-44a4-b3dc-ac015bf65264", "ef704a8e-88b7-430a-a217-09bbeea7074f", "crew room" },
    { "bangkok", "61f8efe4-7e9e-4add-b69e-bf40213209c2", "85971c2e-34ae-423f-9653-bc32c5f3e4f7", "restaurant kitchen" },
    { "bangkok", "c2302bad-8e77-4d72-88c2-36ac1ad8c1b4", "c96f9796-0194-47c6-836c-102473cc6c3c", "linen room" },
    { "bangkok", "57e5073f-b4e6-4717-a8db-cbc94cb51087", nullptr, "47 suite" },
    { "bangkok", "83f4f967-71bb-48a1-bc53-1e472a9a1b3e", "07f3479a-29fc-45e0-bb80-e49a41c0c410", "security hut" },
    { "bangkok", "3d59f7ff-11b5-4498-925d-d3a2ea148a4e", "57669117-fbf3-4630-80e3-53e5420a8f30", "bar" },
    { "bangkok", "b33ae290-5ea1-4229-b41f-680a76d40320", "7f6da010-1a96-4783-83e0-48c55a3e7103", "garden" },
    { "bangkok", "9ddbd515-2519-4c16-98aa-0f87af5d8ef5", nullptr, "usual start" },
    { "colorado", "e5c0d1a4-72b0-4cc0-857d-8bb155ea09f4", "59c4f7db-f065-4fac-bc6c-5c7ac3758eed", "demolition area" },
    { "colorado", "370b4106-96f2-4a04-9bc6-029b86b301aa", nullptr, "orchard" },
    { "colorado", "6c943798-8ca7-42cc-861a-becdb32017da", "143c62fc-4bf6-474a-9542-1e81bf93a044", "courtyard garage" },
    { "colorado", "0cd2b917-eb26-4f19-90c2-a5e16eb18cef", "aab7f28d-84d9-47d1-be52-d142f5970086", "hacker room" },
    { "colorado", "1d3a5b4a-5573-4e2d-8a98-d1c881cbd13e", nullptr, "west bridge" },
    { "colorado", "bd0cc571-e4a3-41f1-9b9b-608cdecc09c1", "3dd1467a-72d2-4590-93d8-10807c9f1645", "greenhouse" },
    { "colorado", "53ce9bb6-ef1c-4f17-8951-5b501fb941d4", nullptr, "water tower" },
    { "colorado", "f8ff0b17-b9f5-41ce-b7b1-db8bf6c47f4a", nullptr, "usual start" },
    { "hokkaido", "85ef518f-0e94-4e5e-9fd2-66fb84d2d0bb", nullptr, "spa" },
    { "hokkaido", "fedf6cd3-d076-4037-b7d8-1449726b4c0a", "52992428-8884-48db-9764-e486d17d4804", "sleeping quarters" },
    { "hokkaido", "be6045fd-26ab-4a3b-a6ce-b1ccdf405d09", nullptr, "restaurant" },
    { "hokkaido", "a786fc74-b379-41f4-a4ac-ce970ee88b2c", nullptr, "usual start" },
    { "hokkaido", "2fc483c8-500c-4475-ba5d-e2cdd6ccc64c", "6a25f81d-cf2e-4e47-9b15-0f712a3f71d9", "operating theater" },
    { "hokkaido", "0e7dd303-c9bb-42cc-aca0-70499931d098", "06456d4d-da36-4008-bea5-c0b985a565f5", "ninja" },
    { "hokkaido", "bdc80464-31dd-440d-ad79-2767b923a0a4", nullptr, "morgue" },
    { "hokkaido", "74b1ad25-06cd-41a2-9cf5-9dd5dac7345d", "d6bbbe57-8cc8-45ed-b1cb-d1f9477c4b61", "kitchen" },
    { "hokkaido", "df752dfa-623d-4750-83a6-8b4aba1d8e08", "d9e0fbe7-ff74-4030-bed6-5a33a01acead", "garden" },
};

// The server gives everybody in a round the same seed and each player a slot of their own, so shuffling the same list
// the same way and taking the entry of the slot gives every player a different place.
inline const Start* PickStart(const char* p_Map, uint32_t p_Seed, uint32_t p_Slot) {
    std::vector<const Start*> s_All;
    for (const Start& s : kStarts)
        if (std::strcmp(s.map, p_Map) == 0) s_All.push_back(&s);
    if (s_All.empty()) return nullptr;
    // written out, because std::shuffle differs between compilers and the players may be on Windows and on a Mac
    for (size_t i = s_All.size() - 1; i > 0; --i) {
        p_Seed = p_Seed * 1664525u + 1013904223u;
        std::swap(s_All[i], s_All[(p_Seed >> 8) % (i + 1)]);
    }
    return s_All[p_Slot % s_All.size()];
}

} // namespace versus
