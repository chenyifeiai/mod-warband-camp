/*
 * Warband Homestead — Personal Independent Instanced Housing (Map 169)
 * Part of mod-warband-camp for Soulcore 7.x
 */

#ifndef WARBAND_HOMESTEAD_H
#define WARBAND_HOMESTEAD_H

#include "Define.h"
#include "ObjectGuid.h"
#include "WarbandCamp.h"
#include <string>
#include <vector>

class Player;
class GameObject;
class Map;

namespace WarbandHomestead
{
    constexpr uint32 HOMESTEAD_DEFAULT_MAP_ID = 920;
    uint32 GetHomesteadMapId();
    constexpr float  HOMESTEAD_RADIUS = 90.0f;
    constexpr uint32 HOMESTEAD_DEFAULT_MAX_PROPS = 400;
    constexpr uint32 HOMESTEAD_MAX_BLUEPRINTS = 5;
    constexpr uint64 HOMESTEAD_OBJ_ID_BASE = 500000000ULL;

    bool IsHomesteadEnabled();
    uint32 GetMaxProps();
    bool IsHouseEntry(uint32 entry);

    // Checks if the player is currently inside THEIR OWN personal homestead instance.
    bool IsPlayerInOwnHomestead(Player* player);
    // Checks if the player is inside ANY personal homestead instance (own or visiting).
    bool IsPlayerInAnyHomestead(Player* player);
    bool IsPositionInOwnHomestead(Player* player, float x, float y);

    // Bridge helpers called by WarbandCamp::* so GOMove & .camp commands work transparently inside Map 169
    bool GetHomesteadObject(uint32 accountId, uint64 propId, WarbandCamp::CampObjectRecord& outRecord);
    bool IsHomesteadObjectOwnedByAccount(uint32 accountId, uint64 propId);
    uint64 FindNearestHomesteadObject(Player* player, float maxDist = 25.0f);
    std::vector<uint64> FindNearbyHomesteadObjects(Player* player, float range = 40.0f);
    GameObject* GetLiveHomesteadGameObject(Player* player, uint64 propId);
    uint64 GetHomesteadObjectIdFromGameObject(GameObject const* go);

    uint64 PlaceHomesteadObject(Player* player, uint32 entry, float x, float y, float z, float o, float scale, std::string& outError);
    bool MoveHomesteadObject(Player* player, uint64 propId, float x, float y, float z, float o, std::string& outError);
    bool ScaleHomesteadObject(Player* player, uint64 propId, float scale, std::string& outError);
    bool DeleteHomesteadObject(Player* player, uint64 propId, std::string& outError);
    void DespawnHomesteadProp(Map* map, uint64 propId);

    void LoadConfig();
}

void AddWarbandHomesteadScripts();

#endif // WARBAND_HOMESTEAD_H
