/*
 * Warband Homestead — Personal Independent Instanced Housing (Map 169)
 * Part of mod-warband-camp for Soulcore 7.x
 *
 * Uses native Emerald Dream (Map 169, InstanceType=2, allowMount=1) with
 * forced instance IDs so every Warband account gets an unlimited, completely
 * isolated private homestead instance. Zero client MPQ patches required.
 */

#include "WarbandHomestead.h"
#include "WarbandCamp.h"
#include "GOMove.h"

#include "ScriptMgr.h"
#include "AllMapScript.h"
#include "Chat.h"
#include "CommandScript.h"
#include "Configuration/Config.h"
#include "DatabaseEnv.h"
#include "GameObject.h"
#include "Group.h"
#include "Log.h"
#include "Map.h"
#include "MapInstanced.h"
#include "MapMgr.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "StringFormat.h"
#include "WorldSession.h"

#if defined(MOD_PLAYERBOTS)
#include "PlayerbotAI.h"
#include "PlayerbotMgr.h"
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <ctime>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

using namespace Acore::ChatCommands;

namespace
{
    using namespace WarbandHomestead;

    std::atomic<bool>   g_homeEnabled{true};
    std::atomic<uint32> g_homeMaxProps{HOMESTEAD_DEFAULT_MAX_PROPS};

    constexpr uint32 DEFAULT_CAMPFIRE_ENTRY = 182059;
    constexpr float  HOME_SPAWN_OFFSET_X = -18.0f;
    constexpr float  HOME_ALT_RING = 8.0f;
    constexpr uint32 HOME_MAX_ALTS = 8;

    enum HomePrivacy : uint8
    {
        HOME_PRIV_PUBLIC  = 0,
        HOME_PRIV_PARTY   = 1,
        HOME_PRIV_GUILD   = 2,
        HOME_PRIV_PRIVATE = 3
    };

    struct PlotDef
    {
        char const* key;
        char const* nameZh;
        float cx, cy, cz, co;
    };

    PlotDef const g_plots[] =
    {
        { "verdant", "翠绿原野·阳光谷地", -3366.67f, -1166.67f, 148.46f, 0.0f },
        { "forest",  "翡翠森林·林间高地",  1500.00f, -2766.67f, 264.09f, 0.0f },
    };

    struct HouseDef
    {
        char const* key;
        uint32 entry;
        char const* nameZh;
    };

    HouseDef const g_houses[] =
    {
        { "redridge",  990201, "阳光红脊农舍" },
        { "twostory",  990202, "双层领主木屋" },
        { "northrend", 990203, "诺森德原木别墅" },
        { "chapel",    990204, "光耀星穹礼堂" },
        { "druid",     990205, "翡翠德鲁伊高塔" },
        { "orc",       990206, "兽人氏族议事厅" },
        { "tauren",    990207, "草原德鲁伊大帐" },
        { "stable",    990208, "红脊骏马马厩" },
    };

    PlotDef const* FindPlot(std::string const& key)
    {
        for (PlotDef const& p : g_plots)
            if (key == p.key)
                return &p;
        return &g_plots[0];
    }

    HouseDef const* FindHouse(std::string const& key)
    {
        for (HouseDef const& h : g_houses)
            if (key == h.key)
                return &h;
        return nullptr;
    }

    char const* PrivacyNameZh(uint8 priv)
    {
        switch (priv)
        {
            case HOME_PRIV_PARTY:   return "仅小队";
            case HOME_PRIV_GUILD:   return "仅公会";
            case HOME_PRIV_PRIVATE: return "仅自己";
            default:                return "公开";
        }
    }

    std::string ToLowerStr(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    }

    float Dist2D(float ax, float ay, float bx, float by)
    {
        float const dx = ax - bx;
        float const dy = ay - by;
        return std::sqrt(dx * dx + dy * dy);
    }

    std::string EscapeSql(std::string const& in)
    {
        std::string out = in;
        CharacterDatabase.EscapeString(out);
        return out;
    }

    struct HomesteadObject
    {
        uint64 id = 0;
        uint32 accountId = 0;
        uint32 entry = 0;
        float x = 0.0f, y = 0.0f, z = 0.0f, o = 0.0f;
        float scale = 1.0f;
        bool isHouse = false;
    };

    struct Homestead
    {
        uint32 accountId = 0;
        std::string plotKey = "verdant";
        std::string houseKey = "redridge";
        uint64 houseObjId = 0;
        uint8 privacy = HOME_PRIV_PUBLIC;
        std::string greeting;
        uint32 lastActive = 0;
        std::vector<HomesteadObject> objects;
    };

    std::recursive_mutex g_homeMutex;
    std::unordered_map<uint32, Homestead> g_homesteads;               // accountId -> Homestead
    std::unordered_map<uint32, uint32> g_ownerToInstance;             // accountId -> Map 169 instanceId
    std::unordered_map<uint32, uint32> g_instanceToOwner;             // Map 169 instanceId -> accountId
    // instanceId -> (objId -> live ObjectGuid)
    std::unordered_map<uint32, std::unordered_map<uint64, ObjectGuid>> g_liveByInstance;
    std::unordered_map<ObjectGuid, uint64> g_guidToHomeObjId;
    std::unordered_map<ObjectGuid, uint32> g_playerRestFlag;          // playerGuid -> 1 if home granted rest flag
    std::unordered_map<ObjectGuid, uint32> g_lastGreetedHomeOwner;    // playerGuid -> ownerAccountId

    std::string GetOwnerName(uint32 accountId)
    {
        if (QueryResult r = CharacterDatabase.Query(
                "SELECT name FROM characters WHERE account = {} ORDER BY logout_time DESC LIMIT 1", accountId))
            return r->Fetch()[0].Get<std::string>();
        return "未知领主";
    }

    bool CanAccessHomestead(Player* visitor, Homestead const& home)
    {
        if (!visitor || !visitor->GetSession())
            return false;

        if (visitor->GetSession()->GetSecurity() >= SEC_GAMEMASTER)
            return true;

        if (visitor->GetSession()->GetAccountId() == home.accountId)
            return true;

        if (home.privacy == HOME_PRIV_PUBLIC)
            return true;

        if (home.privacy == HOME_PRIV_PRIVATE)
            return false;

        if (home.privacy == HOME_PRIV_PARTY)
        {
            if (Group* grp = visitor->GetGroup())
            {
                for (GroupReference* itr = grp->GetFirstMember(); itr != nullptr; itr = itr->next())
                {
                    if (Player* member = itr->GetSource())
                        if (member->GetSession() && member->GetSession()->GetAccountId() == home.accountId)
                            return true;
                }
            }
            return false;
        }

        if (home.privacy == HOME_PRIV_GUILD)
        {
            uint32 const guildId = visitor->GetGuildId();
            if (!guildId)
                return false;
            QueryResult r = CharacterDatabase.Query(
                "SELECT 1 FROM characters WHERE account = {} AND guildid = {} LIMIT 1",
                home.accountId, guildId);
            return r != nullptr;
        }

        return false;
    }

    Homestead& EnsureHomesteadLocked(uint32 accountId)
    {
        auto it = g_homesteads.find(accountId);
        if (it != g_homesteads.end())
            return it->second;

        Homestead h;
        h.accountId = accountId;
        h.plotKey = "verdant";
        h.houseKey = "redridge";
        h.privacy = HOME_PRIV_PUBLIC;
        h.lastActive = uint32(time(nullptr));

        if (QueryResult r = CharacterDatabase.Query(
                "SELECT plot_key, house_key, house_obj_id, privacy, greeting, last_active "
                "FROM mod_warband_homestead WHERE account_id = {}", accountId))
        {
            Field* f = r->Fetch();
            h.plotKey = f[0].Get<std::string>();
            h.houseKey = f[1].Get<std::string>();
            h.houseObjId = f[2].Get<uint64>();
            h.privacy = f[3].Get<uint8>();
            h.greeting = f[4].Get<std::string>();
            h.lastActive = f[5].Get<uint32>();
        }
        else
        {
            CharacterDatabase.DirectExecute(
                "INSERT IGNORE INTO mod_warband_homestead "
                "(account_id, plot_key, house_key, house_obj_id, privacy, greeting, last_active) "
                "VALUES ({}, 'verdant', 'redridge', 0, 0, '', {})",
                accountId, h.lastActive);
        }

        if (QueryResult ro = CharacterDatabase.Query(
                "SELECT id, entry, pos_x, pos_y, pos_z, orientation, scale, is_house "
                "FROM mod_warband_homestead_object WHERE account_id = {} ORDER BY id", accountId))
        {
            do
            {
                Field* f = ro->Fetch();
                HomesteadObject obj;
                obj.id = f[0].Get<uint64>();
                obj.accountId = accountId;
                obj.entry = f[1].Get<uint32>();
                obj.x = f[2].Get<float>();
                obj.y = f[3].Get<float>();
                obj.z = f[4].Get<float>();
                obj.o = f[5].Get<float>();
                obj.scale = f[6].IsNull() ? 1.0f : f[6].Get<float>();
                obj.isHouse = f[7].Get<uint8>() != 0;
                h.objects.push_back(obj);
            } while (ro->NextRow());
        }

        auto [insIt, _] = g_homesteads.emplace(accountId, std::move(h));
        return insIt->second;
    }

    ObjectGuid SpawnHomeGo(Map* map, uint32 entry, float x, float y, float z, float o, float scale)
    {
        if (!map)
            return ObjectGuid::Empty;

        GameObjectTemplate const* tpl = sObjectMgr->GetGameObjectTemplate(entry);
        if (!tpl)
            return ObjectGuid::Empty;

        GameObject* go = new GameObject();
        ObjectGuid::LowType const guidLow = map->GenerateLowGuid<HighGuid::GameObject>();
        G3D::Quat const rot = G3D::Quat::fromAxisAngleRotation(G3D::Vector3::unitZ(), o);

        if (!go->Create(guidLow, entry, map, PHASEMASK_NORMAL, x, y, z, o, rot, 0, GO_STATE_READY))
        {
            delete go;
            return ObjectGuid::Empty;
        }

        if (scale > 0.0f && std::fabs(scale - 1.0f) > 0.001f)
            go->SetObjectScale(scale);

        go->SetRespawnTime(0);

        if (!map->AddToMap(go))
        {
            delete go;
            return ObjectGuid::Empty;
        }

        return go->GetGUID();
    }

    uint64 InsertHomesteadObjDb(uint32 accountId, uint32 entry, float x, float y, float z, float o, float scale, bool isHouse)
    {
        CharacterDatabase.DirectExecute(
            "INSERT INTO mod_warband_homestead_object "
            "(account_id, entry, pos_x, pos_y, pos_z, orientation, scale, is_house) "
            "VALUES ({}, {}, {:.4f}, {:.4f}, {:.4f}, {:.4f}, {:.2f}, {})",
            accountId, entry, x, y, z, o, scale, isHouse ? 1 : 0);

        if (QueryResult r = CharacterDatabase.Query(
                "SELECT id FROM mod_warband_homestead_object WHERE account_id = {} ORDER BY id DESC LIMIT 1", accountId))
            return r->Fetch()[0].Get<uint64>();
        return 0;
    }

    void DespawnHomeGoInMap(Map* map, uint64 objId)
    {
        if (!map)
            return;

        uint32 const instId = map->GetInstanceId();
        auto instIt = g_liveByInstance.find(instId);
        if (instIt == g_liveByInstance.end())
            return;

        auto objIt = instIt->second.find(objId);
        if (objIt == instIt->second.end())
            return;

        ObjectGuid const guid = objIt->second;
        instIt->second.erase(objIt);
        g_guidToHomeObjId.erase(guid);

        if (GameObject* go = map->GetGameObject(guid))
        {
            go->SetRespawnTime(0);
            go->Delete();
        }
    }

    void SeedStarterHomesteadLocked(Homestead& home, Map* map)
    {
        if (!home.objects.empty())
            return;

        PlotDef const* plot = FindPlot(home.plotKey);
        float centerZ = plot->cz;
        if (map)
        {
            float const gz = map->GetHeight(PHASEMASK_NORMAL, plot->cx, plot->cy, plot->cz + 20.0f, true, MAX_FALL_DISTANCE);
            if (gz > INVALID_HEIGHT && std::fabs(gz - plot->cz) < 30.0f)
                centerZ = gz;
        }

        // 1. Place starter main house shell (redridge cottage)
        HouseDef const* house = FindHouse(home.houseKey);
        if (!house)
            house = &g_houses[0];

        if (sObjectMgr->GetGameObjectTemplate(house->entry))
        {
            uint64 const hid = InsertHomesteadObjDb(home.accountId, house->entry, plot->cx, plot->cy, centerZ, plot->co, 1.0f, true);
            if (hid)
            {
                HomesteadObject obj{ hid, home.accountId, house->entry, plot->cx, plot->cy, centerZ, plot->co, 1.0f, true };
                home.objects.push_back(obj);
                home.houseKey = house->key;
                home.houseObjId = hid;
                CharacterDatabase.Execute(
                    "UPDATE mod_warband_homestead SET house_key = '{}', house_obj_id = {} WHERE account_id = {}",
                    house->key, hid, home.accountId);
            }
        }

        // 2. Place a cozy campfire in the front yard
        if (sObjectMgr->GetGameObjectTemplate(DEFAULT_CAMPFIRE_ENTRY))
        {
            float const fx = plot->cx - 12.0f;
            float const fy = plot->cy + 4.0f;
            float fz = centerZ;
            if (map)
            {
                float const gz = map->GetHeight(PHASEMASK_NORMAL, fx, fy, centerZ + 20.0f, true, MAX_FALL_DISTANCE);
                if (gz > INVALID_HEIGHT && std::fabs(gz - centerZ) < 15.0f)
                    fz = gz;
            }
            uint64 const cid = InsertHomesteadObjDb(home.accountId, DEFAULT_CAMPFIRE_ENTRY, fx, fy, fz, 0.0f, 1.0f, false);
            if (cid)
                home.objects.push_back({ cid, home.accountId, DEFAULT_CAMPFIRE_ENTRY, fx, fy, fz, 0.0f, 1.0f, false });
        }
    }

    void MaterialiseHomesteadLocked(Homestead& home, Map* map)
    {
        if (!map)
            return;

        uint32 const instId = map->GetInstanceId();
        auto& liveMap = g_liveByInstance[instId];

        for (HomesteadObject const& obj : home.objects)
        {
            auto it = liveMap.find(obj.id);
            if (it != liveMap.end())
            {
                if (map->GetGameObject(it->second))
                    continue;
                g_guidToHomeObjId.erase(it->second);
                liveMap.erase(it);
            }

            ObjectGuid const guid = SpawnHomeGo(map, obj.entry, obj.x, obj.y, obj.z, obj.o, obj.scale);
            if (guid)
            {
                liveMap[obj.id] = guid;
                g_guidToHomeObjId[guid] = obj.id;
            }
        }
    }

    uint32 GetOrReserveInstanceIdLocked(uint32 ownerAccountId)
    {
        auto it = g_ownerToInstance.find(ownerAccountId);
        if (it != g_ownerToInstance.end())
        {
            // Verify still alive if MapInstanced exists
            if (Map* base = sMapMgr->FindBaseMap(HOMESTEAD_MAP_ID))
            {
                if (base->Instanceable() && static_cast<MapInstanced*>(base)->FindInstanceMap(it->second))
                    return it->second;
            }
            // Instance was destroyed without hook or not yet created -> keep id if unused
            if (g_instanceToOwner.count(it->second) && g_instanceToOwner[it->second] == ownerAccountId)
                return it->second;
        }

        uint32 const newInstId = sMapMgr->GenerateInstanceId();
        g_ownerToInstance[ownerAccountId] = newInstId;
        g_instanceToOwner[newInstId] = ownerAccountId;
        return newInstId;
    }

    void SaveReturnLocation(Player* p)
    {
        if (!p || p->GetMapId() == HOMESTEAD_MAP_ID)
            return;
        if (p->GetMap() && p->GetMap()->Instanceable())
            return;
        if (p->InBattleground() || p->InArena())
            return;

        CharacterDatabase.Execute(
            "REPLACE INTO mod_warband_homestead_return (guid, map, pos_x, pos_y, pos_z, orientation, saved_at) "
            "VALUES ({}, {}, {:.4f}, {:.4f}, {:.4f}, {:.4f}, {})",
            p->GetGUID().GetCounter(), p->GetMapId(),
            p->GetPositionX(), p->GetPositionY(), p->GetPositionZ(), p->GetOrientation(),
            uint32(time(nullptr)));
    }

    bool TeleportToHomestead(Player* player, uint32 ownerAccountId, std::string& outError)
    {
        if (!player || !player->GetSession())
        {
            outError = "无效的玩家对象。";
            return false;
        }

        if (player->IsInCombat())
        {
            outError = "战斗中无法传送进出独立家园。";
            return false;
        }
        if (player->HasUnitState(UNIT_STATE_STUNNED | UNIT_STATE_FLEEING | UNIT_STATE_CONFUSED | UNIT_STATE_ROOT))
        {
            outError = "当前状态无法传送。";
            return false;
        }
        if (!player->IsAlive() || player->HasPlayerFlag(PLAYER_FLAGS_GHOST))
        {
            outError = "灵魂或死亡状态下无法进入独立家园。";
            return false;
        }
        if (player->InBattleground() || player->InArena() || player->IsSpectator())
        {
            outError = "战场或竞技场内无法前往独立家园。";
            return false;
        }
        if (player->IsInFlight() || player->IsFalling())
        {
            outError = "请先落地后再前往独立家园。";
            return false;
        }

        uint32 targetInstId = 0;
        PlotDef const* plot = nullptr;
        {
            std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
            Homestead& home = EnsureHomesteadLocked(ownerAccountId);
            if (!CanAccessHomestead(player, home))
            {
                outError = Acore::StringFormat("该家园当前访问权限为「{}」，你暂时无法进入。", PrivacyNameZh(home.privacy));
                return false;
            }
            plot = FindPlot(home.plotKey);
            targetInstId = GetOrReserveInstanceIdLocked(ownerAccountId);
        }

        SaveReturnLocation(player);

        float const sx = plot->cx + HOME_SPAWN_OFFSET_X;
        float const sy = plot->cy;
        float sz = plot->cz;

        player->SetForcedInstanceId(HOMESTEAD_MAP_ID, targetInstId);
        if (!player->TeleportTo(HOMESTEAD_MAP_ID, sx, sy, sz, plot->co))
        {
            player->ClearForcedInstanceId();
            outError = "传送失败，请稍后重试。";
            return false;
        }
        return true;
    }

    uint32 GetBlueprintCount(uint32 accountId)
    {
        if (QueryResult r = CharacterDatabase.Query(
                "SELECT COUNT(*) FROM mod_warband_homestead_blueprint WHERE account_id = {}", accountId))
            return static_cast<uint32>(r->Fetch()[0].Get<uint64>());
        return 0;
    }

    void DescribeHomestead(ChatHandler* handler, Homestead const& h)
    {
        PlotDef const* plot = FindPlot(h.plotKey);
        HouseDef const* house = FindHouse(h.houseKey);
        char const* houseName = (h.houseKey == "none") ? "无主房" : (house ? house->nameZh : "自定义");
        uint32 const cnt = static_cast<uint32>(h.objects.size());
        uint32 const maxP = g_homeMaxProps.load();
        uint32 const bpCnt = GetBlueprintCount(h.accountId);

        handler->PSendSysMessage(
            "独立家园：地块【{}】｜主房【{}】｜权限【{}】｜已摆 {} / {} 件｜蓝图 {} / {} 套",
            plot->nameZh, houseName, PrivacyNameZh(h.privacy),
            cnt, maxP, bpCnt, HOMESTEAD_MAX_BLUEPRINTS);

        if (!h.greeting.empty())
            handler->PSendSysMessage("家园欢迎语：\"|cff00ff00{}|r\"", h.greeting);
    }

    uint32 GetHomesteadOwnerOfMapLocked(Map const* map)
    {
        if (!map || map->GetId() != HOMESTEAD_MAP_ID)
            return 0;
        auto it = g_instanceToOwner.find(map->GetInstanceId());
        return (it != g_instanceToOwner.end()) ? it->second : 0;
    }

    std::string BuildBlueprintPayloadLocked(Homestead const& h)
    {
        PlotDef const* plot = FindPlot(h.plotKey);
        std::ostringstream oss;
        for (size_t i = 0; i < h.objects.size(); ++i)
        {
            HomesteadObject const& o = h.objects[i];
            if (i > 0)
                oss << ';';
            oss << o.entry << ','
                << (o.x - plot->cx) << ','
                << (o.y - plot->cy) << ','
                << (o.z - plot->cz) << ','
                << o.o << ','
                << o.scale << ','
                << (o.isHouse ? 1 : 0);
        }
        return oss.str();
    }

    bool SwitchHouseLocked(Homestead& home, Map* map, std::string const& rawKey, std::string& outMsg)
    {
        std::string const key = ToLowerStr(rawKey);
        PlotDef const* plot = FindPlot(home.plotKey);

        // Remove existing house object if any
        for (size_t i = 0; i < home.objects.size(); )
        {
            if (home.objects[i].isHouse || (home.houseObjId && home.objects[i].id == home.houseObjId))
            {
                uint64 const oldId = home.objects[i].id;
                if (map)
                    DespawnHomeGoInMap(map, oldId);
                CharacterDatabase.Execute("DELETE FROM mod_warband_homestead_object WHERE id = {}", oldId);
                home.objects.erase(home.objects.begin() + i);
            }
            else
            {
                ++i;
            }
        }
        home.houseObjId = 0;

        if (key == "none" || key == "clear")
        {
            home.houseKey = "none";
            CharacterDatabase.Execute(
                "UPDATE mod_warband_homestead SET house_key = 'none', house_obj_id = 0 WHERE account_id = {}",
                home.accountId);
            outMsg = "已收起主建筑外壳（院子与室内摆件已全部保留）。";
            return true;
        }

        HouseDef const* def = FindHouse(key);
        if (!def)
        {
            outMsg = "未找到该主房风格，可选：redridge / twostory / northrend / chapel / druid / orc / tauren / stable / none";
            return false;
        }

        if (!sObjectMgr->GetGameObjectTemplate(def->entry))
        {
            outMsg = Acore::StringFormat("主房模板 {} 尚未导入数据库，请联系管理员导入建筑 SQL。", def->entry);
            return false;
        }

        float z = plot->cz;
        if (map)
        {
            float const gz = map->GetHeight(PHASEMASK_NORMAL, plot->cx, plot->cy, plot->cz + 20.0f, true, MAX_FALL_DISTANCE);
            if (gz > INVALID_HEIGHT && std::fabs(gz - plot->cz) < 30.0f)
                z = gz;
        }

        uint64 const newId = InsertHomesteadObjDb(home.accountId, def->entry, plot->cx, plot->cy, z, plot->co, 1.0f, true);
        if (!newId)
        {
            outMsg = "写入主建筑失败，请稍后再试。";
            return false;
        }

        HomesteadObject obj{ newId, home.accountId, def->entry, plot->cx, plot->cy, z, plot->co, 1.0f, true };
        home.objects.push_back(obj);
        home.houseKey = def->key;
        home.houseObjId = newId;

        CharacterDatabase.Execute(
            "UPDATE mod_warband_homestead SET house_key = '{}', house_obj_id = {} WHERE account_id = {}",
            def->key, newId, home.accountId);

        if (map)
        {
            ObjectGuid const guid = SpawnHomeGo(map, def->entry, obj.x, obj.y, obj.z, obj.o, 1.0f);
            if (guid)
            {
                g_liveByInstance[map->GetInstanceId()][newId] = guid;
                g_guidToHomeObjId[guid] = newId;
            }
        }

        outMsg = Acore::StringFormat("已将主建筑外壳切换为【{}】（院子与摆件已完整保留）。", def->nameZh);
        return true;
    }

    void ClearAllHomeObjectsLocked(Homestead& home, Map* map)
    {
        for (HomesteadObject const& o : home.objects)
        {
            if (map)
                DespawnHomeGoInMap(map, o.id);
        }
        home.objects.clear();
        home.houseObjId = 0;
        CharacterDatabase.Execute("DELETE FROM mod_warband_homestead_object WHERE account_id = {}", home.accountId);
    }
}

namespace WarbandHomestead
{
    bool IsHomesteadEnabled()
    {
        return g_homeEnabled.load();
    }

    uint32 GetMaxProps()
    {
        return g_homeMaxProps.load();
    }

    bool IsHouseEntry(uint32 entry)
    {
        for (HouseDef const& h : g_houses)
            if (h.entry == entry)
                return true;
        return false;
    }

    bool IsPlayerInAnyHomestead(Player* player)
    {
        return player && player->GetMapId() == HOMESTEAD_MAP_ID;
    }

    bool IsPlayerInOwnHomestead(Player* player)
    {
        if (!player || !player->GetSession() || player->GetMapId() != HOMESTEAD_MAP_ID)
            return false;

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        uint32 const ownerAcc = GetHomesteadOwnerOfMapLocked(player->GetMap());
        return ownerAcc != 0 && ownerAcc == player->GetSession()->GetAccountId();
    }

    bool IsPositionInOwnHomestead(Player* player, float x, float y)
    {
        if (!IsPlayerInOwnHomestead(player))
            return false;

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Homestead const& home = EnsureHomesteadLocked(player->GetSession()->GetAccountId());
        PlotDef const* plot = FindPlot(home.plotKey);
        return Dist2D(plot->cx, plot->cy, x, y) <= HOMESTEAD_RADIUS;
    }

    bool GetHomesteadObject(uint32 accountId, uint64 propId, WarbandCamp::CampObjectRecord& outRecord)
    {
        if (propId < HOMESTEAD_OBJ_ID_BASE)
            return false;

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        for (auto const& [acc, home] : g_homesteads)
        {
            if (accountId != 0 && acc != accountId)
                continue;

            for (HomesteadObject const& o : home.objects)
            {
                if (o.id == propId)
                {
                    outRecord.id = o.id;
                    outRecord.accountId = o.accountId;
                    outRecord.spawnGuid = static_cast<uint32>(o.id);
                    outRecord.entry = o.entry;
                    outRecord.map = HOMESTEAD_MAP_ID;
                    outRecord.x = o.x;
                    outRecord.y = o.y;
                    outRecord.z = o.z;
                    outRecord.orientation = o.o;
                    outRecord.scale = o.scale;
                    outRecord.phaseMask = PHASEMASK_NORMAL;
                    outRecord.liveGuid = ObjectGuid::Empty;
                    auto instIt = g_ownerToInstance.find(acc);
                    if (instIt != g_ownerToInstance.end())
                    {
                        auto lmIt = g_liveByInstance.find(instIt->second);
                        if (lmIt != g_liveByInstance.end())
                        {
                            auto goIt = lmIt->second.find(propId);
                            if (goIt != lmIt->second.end())
                                outRecord.liveGuid = goIt->second;
                        }
                    }
                    return true;
                }
            }
        }
        return false;
    }

    bool IsHomesteadObjectOwnedByAccount(uint32 accountId, uint64 propId)
    {
        if (propId < HOMESTEAD_OBJ_ID_BASE)
            return false;

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        auto it = g_homesteads.find(accountId);
        if (it == g_homesteads.end())
            return false;
        for (HomesteadObject const& o : it->second.objects)
            if (o.id == propId)
                return true;
        return false;
    }

    uint64 FindNearestHomesteadObject(Player* player, float maxDist)
    {
        if (!IsPlayerInOwnHomestead(player))
            return 0;

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Map* map = player->GetMap();
        uint32 const instId = map->GetInstanceId();
        auto lmIt = g_liveByInstance.find(instId);
        if (lmIt == g_liveByInstance.end())
            return 0;

        uint64 bestId = 0;
        float bestDist = maxDist;
        for (auto const& [objId, guid] : lmIt->second)
        {
            if (GameObject* go = map->GetGameObject(guid))
            {
                float const d = player->GetDistance(go);
                if (d < bestDist)
                {
                    bestDist = d;
                    bestId = objId;
                }
            }
        }
        return bestId;
    }

    std::vector<uint64> FindNearbyHomesteadObjects(Player* player, float range)
    {
        std::vector<uint64> res;
        if (!IsPlayerInOwnHomestead(player))
            return res;

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Map* map = player->GetMap();
        auto lmIt = g_liveByInstance.find(map->GetInstanceId());
        if (lmIt == g_liveByInstance.end())
            return res;

        for (auto const& [objId, guid] : lmIt->second)
        {
            if (GameObject* go = map->GetGameObject(guid))
                if (player->GetDistance(go) <= range)
                    res.push_back(objId);
        }
        return res;
    }

    GameObject* GetLiveHomesteadGameObject(Player* player, uint64 propId)
    {
        if (!player || propId < HOMESTEAD_OBJ_ID_BASE || player->GetMapId() != HOMESTEAD_MAP_ID)
            return nullptr;

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Map* map = player->GetMap();
        auto lmIt = g_liveByInstance.find(map->GetInstanceId());
        if (lmIt == g_liveByInstance.end())
            return nullptr;

        auto goIt = lmIt->second.find(propId);
        return (goIt != lmIt->second.end()) ? map->GetGameObject(goIt->second) : nullptr;
    }

    uint64 GetHomesteadObjectIdFromGameObject(GameObject const* go)
    {
        if (!go)
            return 0;
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        auto it = g_guidToHomeObjId.find(go->GetGUID());
        return (it != g_guidToHomeObjId.end()) ? it->second : 0;
    }

    uint64 PlaceHomesteadObject(Player* player, uint32 entry, float x, float y, float z, float o, float scale, std::string& outError)
    {
        if (!IsPlayerInOwnHomestead(player))
        {
            outError = "请先进入你的个人独立家园（.home go）。";
            return 0;
        }

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        uint32 const accountId = player->GetSession()->GetAccountId();
        Homestead& home = EnsureHomesteadLocked(accountId);
        PlotDef const* plot = FindPlot(home.plotKey);

        if (Dist2D(plot->cx, plot->cy, x, y) > HOMESTEAD_RADIUS)
        {
            outError = "目标位置超出了你的独立庄园边界（半径 90 码）。";
            return 0;
        }

        bool const isGM = (player->GetSession()->GetSecurity() >= SEC_GAMEMASTER);
        if (!WarbandCamp::IsEntryAllowedForCamp(entry, isGM, outError))
            return 0;

        uint32 const maxP = g_homeMaxProps.load();
        if (maxP && home.objects.size() >= maxP)
        {
            outError = Acore::StringFormat("家园摆件已达上限（{} 件），请先收起部分物件。", maxP);
            return 0;
        }

        scale = (scale <= 0.0f) ? 1.0f : std::clamp(scale, 0.1f, 5.0f);
        bool const isHouse = IsHouseEntry(entry);

        uint64 const id = InsertHomesteadObjDb(accountId, entry, x, y, z, o, scale, isHouse);
        if (!id)
        {
            outError = "保存家园物件失败。";
            return 0;
        }

        Map* map = player->GetMap();
        ObjectGuid const guid = SpawnHomeGo(map, entry, x, y, z, o, scale);
        if (!guid)
        {
            CharacterDatabase.Execute("DELETE FROM mod_warband_homestead_object WHERE id = {}", id);
            outError = "在独立家园中生成物件失败。";
            return 0;
        }

        home.objects.push_back({ id, accountId, entry, x, y, z, o, scale, isHouse });
        g_liveByInstance[map->GetInstanceId()][id] = guid;
        g_guidToHomeObjId[guid] = id;

        if (WarbandCamp::IsGOMoveEnabled())
            GOMove::SendAdd(player, id);

        return id;
    }

    bool MoveHomesteadObject(Player* player, uint64 propId, float x, float y, float z, float o, std::string& outError)
    {
        if (!player || propId < HOMESTEAD_OBJ_ID_BASE)
        {
            outError = "无效的家园物件。";
            return false;
        }

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        uint32 const accountId = player->GetSession()->GetAccountId();
        bool const isGM = (player->GetSession()->GetSecurity() >= SEC_GAMEMASTER);

        Homestead* owningHome = nullptr;
        HomesteadObject* targetObj = nullptr;
        for (auto& [acc, home] : g_homesteads)
        {
            for (HomesteadObject& obj : home.objects)
            {
                if (obj.id == propId)
                {
                    owningHome = &home;
                    targetObj = &obj;
                    break;
                }
            }
            if (targetObj)
                break;
        }

        if (!targetObj || !owningHome)
        {
            outError = "未找到该家园物件。";
            return false;
        }

        if (!isGM && targetObj->accountId != accountId)
        {
            outError = "你只能移动自己家园里的物件。";
            return false;
        }

        PlotDef const* plot = FindPlot(owningHome->plotKey);
        if (Dist2D(plot->cx, plot->cy, x, y) > HOMESTEAD_RADIUS)
        {
            outError = "无法将物件移出庄园边界。";
            return false;
        }

        Map* map = player->GetMap();
        if (!map || map->GetId() != HOMESTEAD_MAP_ID)
        {
            outError = "你当前不在独立家园中。";
            return false;
        }

        targetObj->x = x;
        targetObj->y = y;
        targetObj->z = z;
        targetObj->o = o;

        CharacterDatabase.Execute(
            "UPDATE mod_warband_homestead_object SET pos_x = {:.4f}, pos_y = {:.4f}, pos_z = {:.4f}, orientation = {:.4f} WHERE id = {}",
            x, y, z, o, propId);

        DespawnHomeGoInMap(map, propId);
        ObjectGuid const guid = SpawnHomeGo(map, targetObj->entry, x, y, z, o, targetObj->scale);
        if (guid)
        {
            g_liveByInstance[map->GetInstanceId()][propId] = guid;
            g_guidToHomeObjId[guid] = propId;
        }
        return true;
    }

    bool ScaleHomesteadObject(Player* player, uint64 propId, float scale, std::string& outError)
    {
        if (!player || scale <= 0.0f || propId < HOMESTEAD_OBJ_ID_BASE)
        {
            outError = "无效的缩放参数。";
            return false;
        }

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        uint32 const accountId = player->GetSession()->GetAccountId();
        bool const isGM = (player->GetSession()->GetSecurity() >= SEC_GAMEMASTER);

        HomesteadObject* targetObj = nullptr;
        for (auto& [acc, home] : g_homesteads)
        {
            for (HomesteadObject& obj : home.objects)
            {
                if (obj.id == propId)
                {
                    targetObj = &obj;
                    break;
                }
            }
            if (targetObj)
                break;
        }

        if (!targetObj)
        {
            outError = "未找到该家园物件。";
            return false;
        }
        if (!isGM && targetObj->accountId != accountId)
        {
            outError = "你只能缩放自己家园里的物件。";
            return false;
        }

        float const clamped = std::clamp(scale, 0.1f, 5.0f);
        targetObj->scale = clamped;
        CharacterDatabase.Execute(
            "UPDATE mod_warband_homestead_object SET scale = {:.2f} WHERE id = {}", clamped, propId);

        Map* map = player->GetMap();
        if (map && map->GetId() == HOMESTEAD_MAP_ID)
        {
            DespawnHomeGoInMap(map, propId);
            ObjectGuid const guid = SpawnHomeGo(map, targetObj->entry, targetObj->x, targetObj->y, targetObj->z, targetObj->o, clamped);
            if (guid)
            {
                g_liveByInstance[map->GetInstanceId()][propId] = guid;
                g_guidToHomeObjId[guid] = propId;
            }
        }
        return true;
    }

    bool DeleteHomesteadObject(Player* player, uint64 propId, std::string& outError)
    {
        if (!player || propId < HOMESTEAD_OBJ_ID_BASE)
        {
            outError = "无效的家园物件。";
            return false;
        }

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        uint32 const accountId = player->GetSession()->GetAccountId();
        bool const isGM = (player->GetSession()->GetSecurity() >= SEC_GAMEMASTER);

        Homestead* owningHome = nullptr;
        size_t idx = 0;
        bool found = false;
        for (auto& [acc, home] : g_homesteads)
        {
            for (size_t i = 0; i < home.objects.size(); ++i)
            {
                if (home.objects[i].id == propId)
                {
                    owningHome = &home;
                    idx = i;
                    found = true;
                    break;
                }
            }
            if (found)
                break;
        }

        if (!found || !owningHome)
        {
            outError = "未找到该家园物件。";
            return false;
        }

        if (!isGM && owningHome->objects[idx].accountId != accountId)
        {
            outError = "你只能收起自己家园里的物件。";
            return false;
        }

        Map* map = player->GetMap();
        DespawnHomeGoInMap(map, propId);

        if (owningHome->houseObjId == propId)
        {
            owningHome->houseObjId = 0;
            owningHome->houseKey = "none";
            CharacterDatabase.Execute(
                "UPDATE mod_warband_homestead SET house_key = 'none', house_obj_id = 0 WHERE account_id = {}",
                owningHome->accountId);
        }

        owningHome->objects.erase(owningHome->objects.begin() + idx);
        CharacterDatabase.Execute("DELETE FROM mod_warband_homestead_object WHERE id = {}", propId);

        if (WarbandCamp::IsGOMoveEnabled())
            GOMove::SendRemove(player, propId);

        return true;
    }

    void DespawnHomesteadProp(Map* map, uint64 propId)
    {
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        DespawnHomeGoInMap(map, propId);
    }

    void LoadConfig()
    {
        g_homeEnabled = sConfigMgr->GetOption<bool>("WarbandCamp.Homestead.Enabled", true);
        g_homeMaxProps = sConfigMgr->GetOption<uint32>("WarbandCamp.Homestead.MaxProps", HOMESTEAD_DEFAULT_MAX_PROPS);
    }
}

// -------------------------------------------------------------------------
// Map Lifecycle Script (Auto-materialise & zero-leak cleanup)
// -------------------------------------------------------------------------
class WarbandHomesteadMapScript : public AllMapScript
{
public:
    WarbandHomesteadMapScript()
        : AllMapScript("WarbandHomesteadMapScript",
            { ALLMAPHOOK_ON_PLAYER_ENTER_ALL,
              ALLMAPHOOK_ON_PLAYER_LEAVE_ALL,
              ALLMAPHOOK_ON_DESTROY_INSTANCE,
              ALLMAPHOOK_ON_DESTROY_MAP })
    {
    }

    void OnPlayerEnterAll(Map* map, Player* player) override
    {
        if (!map || !player || !player->GetSession() || map->GetId() != HOMESTEAD_MAP_ID)
            return;
        if (player->GetSession()->IsHeadless())
            return;

        uint32 const instId = map->GetInstanceId();
        uint32 const playerAcc = player->GetSession()->GetAccountId();
        uint32 ownerAcc = 0;
        std::string greeting;

        {
            std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
            auto it = g_instanceToOwner.find(instId);
            if (it == g_instanceToOwner.end())
            {
                // Player logged directly into Map 169 after a server restart
                ownerAcc = playerAcc;
                g_instanceToOwner[instId] = ownerAcc;
                g_ownerToInstance[ownerAcc] = instId;
            }
            else
            {
                ownerAcc = it->second;
            }

            Homestead& home = EnsureHomesteadLocked(ownerAcc);
            if (ownerAcc == playerAcc)
            {
                home.lastActive = uint32(time(nullptr));
                CharacterDatabase.Execute(
                    "UPDATE mod_warband_homestead SET last_active = {} WHERE account_id = {}",
                    home.lastActive, ownerAcc);
                SeedStarterHomesteadLocked(home, map);
            }

            MaterialiseHomesteadLocked(home, map);
            greeting = home.greeting;
            g_playerRestFlag[player->GetGUID()] = 1;
        }

        player->SetRestFlag(REST_FLAG_IN_TAVERN);

        if (ownerAcc == playerAcc)
        {
            ChatHandler(player->GetSession()).SendSysMessage(
                "|cff38bdf8[独立家园]|r 欢迎回到你的专属独立位面家园！可打开战团面板「3D工坊」自由建造装修，使用 |cffffff00.home exit|r 返回大世界。");
        }
        else
        {
            ObjectGuid const pg = player->GetGUID();
            bool shouldGreet = false;
            {
                std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
                if (g_lastGreetedHomeOwner[pg] != ownerAcc)
                {
                    g_lastGreetedHomeOwner[pg] = ownerAcc;
                    shouldGreet = true;
                }
            }
            if (shouldGreet)
            {
                std::string const ownerName = GetOwnerName(ownerAcc);
                if (!greeting.empty())
                    ChatHandler(player->GetSession()).PSendSysMessage(
                        "|cff38bdf8[独立家园]|r 欢迎拜访 |cffffff00{}|r 的私人家园：「{}」", ownerName, greeting);
                else
                    ChatHandler(player->GetSession()).PSendSysMessage(
                        "|cff38bdf8[独立家园]|r 欢迎拜访 |cffffff00{}|r 的私人家园！使用 |cffffff00.home exit|r 返回大世界。", ownerName);
            }
        }
    }

    void OnPlayerLeaveAll(Map* map, Player* player) override
    {
        if (!map || !player || map->GetId() != HOMESTEAD_MAP_ID)
            return;

        bool removeRest = false;
        {
            std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
            auto it = g_playerRestFlag.find(player->GetGUID());
            if (it != g_playerRestFlag.end())
            {
                g_playerRestFlag.erase(it);
                removeRest = true;
            }
            g_lastGreetedHomeOwner.erase(player->GetGUID());
        }

        if (removeRest)
            player->RemoveRestFlag(REST_FLAG_IN_TAVERN);
    }

    void OnDestroyInstance(MapInstanced* /*mapInstanced*/, Map* map) override
    {
        CleanupMap(map);
    }

    void OnDestroyMap(Map* map) override
    {
        CleanupMap(map);
    }

private:
    static void CleanupMap(Map* map)
    {
        if (!map || map->GetId() != HOMESTEAD_MAP_ID)
            return;

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        uint32 const instId = map->GetInstanceId();

        auto lmIt = g_liveByInstance.find(instId);
        if (lmIt != g_liveByInstance.end())
        {
            for (auto const& [objId, guid] : lmIt->second)
                g_guidToHomeObjId.erase(guid);
            g_liveByInstance.erase(lmIt);
        }

        auto ownerIt = g_instanceToOwner.find(instId);
        if (ownerIt != g_instanceToOwner.end())
        {
            uint32 const acc = ownerIt->second;
            g_instanceToOwner.erase(ownerIt);
            auto backIt = g_ownerToInstance.find(acc);
            if (backIt != g_ownerToInstance.end() && backIt->second == instId)
                g_ownerToInstance.erase(backIt);
        }
    }
};

// -------------------------------------------------------------------------
// Startup Table Creation & Config Load
// -------------------------------------------------------------------------
class WarbandHomesteadWorldScript : public WorldScript
{
public:
    WarbandHomesteadWorldScript()
        : WorldScript("WarbandHomesteadWorldScript",
            { WORLDHOOK_ON_AFTER_CONFIG_LOAD, WORLDHOOK_ON_STARTUP })
    {
    }

    void OnAfterConfigLoad(bool /*reload*/) override
    {
        WarbandHomestead::LoadConfig();
    }

    void OnStartup() override
    {
        CharacterDatabase.DirectExecute(
            "CREATE TABLE IF NOT EXISTS mod_warband_homestead ("
            "  account_id INT UNSIGNED NOT NULL,"
            "  plot_key VARCHAR(32) NOT NULL DEFAULT 'verdant',"
            "  house_key VARCHAR(32) NOT NULL DEFAULT 'redridge',"
            "  house_obj_id BIGINT UNSIGNED NOT NULL DEFAULT 0,"
            "  privacy TINYINT UNSIGNED NOT NULL DEFAULT 0,"
            "  greeting VARCHAR(255) NOT NULL DEFAULT '',"
            "  last_active INT UNSIGNED NOT NULL DEFAULT 0,"
            "  created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,"
            "  PRIMARY KEY (account_id)"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci");

        CharacterDatabase.DirectExecute(
            "CREATE TABLE IF NOT EXISTS mod_warband_homestead_object ("
            "  id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,"
            "  account_id INT UNSIGNED NOT NULL,"
            "  entry INT UNSIGNED NOT NULL,"
            "  pos_x FLOAT NOT NULL,"
            "  pos_y FLOAT NOT NULL,"
            "  pos_z FLOAT NOT NULL,"
            "  orientation FLOAT NOT NULL,"
            "  scale FLOAT NOT NULL DEFAULT 1,"
            "  is_house TINYINT UNSIGNED NOT NULL DEFAULT 0,"
            "  placed_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,"
            "  PRIMARY KEY (id),"
            "  KEY idx_account (account_id)"
            ") ENGINE=InnoDB AUTO_INCREMENT=500000000 DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci");

        CharacterDatabase.DirectExecute(
            "CREATE TABLE IF NOT EXISTS mod_warband_homestead_blueprint ("
            "  id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,"
            "  account_id INT UNSIGNED NOT NULL,"
            "  name VARCHAR(64) NOT NULL,"
            "  plot_key VARCHAR(32) NOT NULL DEFAULT 'verdant',"
            "  house_key VARCHAR(32) NOT NULL DEFAULT 'redridge',"
            "  payload MEDIUMTEXT NOT NULL,"
            "  updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP,"
            "  PRIMARY KEY (id),"
            "  UNIQUE KEY uk_acc_name (account_id, name)"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci");

        CharacterDatabase.DirectExecute(
            "CREATE TABLE IF NOT EXISTS mod_warband_homestead_return ("
            "  guid INT UNSIGNED NOT NULL PRIMARY KEY,"
            "  map INT UNSIGNED NOT NULL,"
            "  pos_x FLOAT NOT NULL,"
            "  pos_y FLOAT NOT NULL,"
            "  pos_z FLOAT NOT NULL,"
            "  orientation FLOAT NOT NULL,"
            "  saved_at INT UNSIGNED NOT NULL"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci");

        LOG_INFO("server", "[warbandcamp] Personal Homestead (Map 169) tables verified.");
    }
};

// -------------------------------------------------------------------------
// .home Command Suite
// -------------------------------------------------------------------------
class WarbandHomesteadCommand : public CommandScript
{
public:
    WarbandHomesteadCommand() : CommandScript("WarbandHomesteadCommand") { }

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable bpTable =
        {
            { "list", HandleBpListCommand, SEC_PLAYER, Console::No },
            { "save", HandleBpSaveCommand, SEC_PLAYER, Console::No },
            { "load", HandleBpLoadCommand, SEC_PLAYER, Console::No },
            { "del",  HandleBpDelCommand,  SEC_PLAYER, Console::No },
        };

        static ChatCommandTable homeTable =
        {
            { "go",       HandleGoCommand,       SEC_PLAYER, Console::No },
            { "enter",    HandleGoCommand,       SEC_PLAYER, Console::No },
            { "exit",     HandleExitCommand,     SEC_PLAYER, Console::No },
            { "leave",    HandleExitCommand,     SEC_PLAYER, Console::No },
            { "status",   HandleStatusCommand,   SEC_PLAYER, Console::No },
            { "house",    HandleHouseCommand,    SEC_PLAYER, Console::No },
            { "plot",     HandlePlotCommand,     SEC_PLAYER, Console::No },
            { "privacy",  HandlePrivacyCommand,  SEC_PLAYER, Console::No },
            { "greeting", HandleGreetingCommand, SEC_PLAYER, Console::No },
            { "visit",    HandleVisitCommand,    SEC_PLAYER, Console::No },
            { "alts",     HandleAltsCommand,     SEC_PLAYER, Console::No },
            { "bp",       bpTable },
            { "",         HandleStatusCommand,   SEC_PLAYER, Console::No },
        };

        static ChatCommandTable baseTable =
        {
            { "home", homeTable },
        };
        return baseTable;
    }

    static bool Gate(ChatHandler* handler, Player*& me)
    {
        me = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
        if (!me || !me->GetSession() || me->GetSession()->IsHeadless())
            return false;
        if (!g_homeEnabled.load())
        {
            handler->SendSysMessage("本服暂未启用个人独立位面家园功能。");
            return false;
        }
        return true;
    }

    static bool HandleStatusCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me))
            return true;

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Homestead& home = EnsureHomesteadLocked(me->GetSession()->GetAccountId());
        DescribeHomestead(handler, home);
        return true;
    }

    static bool HandleGoCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me))
            return true;

        std::string err;
        if (!TeleportToHomestead(me, me->GetSession()->GetAccountId(), err))
            handler->PSendSysMessage("|cffff5555[独立家园]|r {}", err);
        return true;
    }

    static bool HandleExitCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me))
            return true;

        if (me->IsInCombat())
        {
            handler->SendSysMessage("战斗中无法离开独立家园。");
            return true;
        }

        uint32 const lowGuid = me->GetGUID().GetCounter();
        if (QueryResult r = CharacterDatabase.Query(
                "SELECT map, pos_x, pos_y, pos_z, orientation FROM mod_warband_homestead_return WHERE guid = {}", lowGuid))
        {
            Field* f = r->Fetch();
            uint32 const mapId = f[0].Get<uint32>();
            float const x = f[1].Get<float>();
            float const y = f[2].Get<float>();
            float const z = f[3].Get<float>();
            float const o = f[4].Get<float>();
            if (me->TeleportTo(mapId, x, y, z, o))
            {
                handler->SendSysMessage("|cff38bdf8[独立家园]|r 已返回大世界。");
                return true;
            }
        }

        me->TeleportTo(me->m_homebindMapId, me->m_homebindX, me->m_homebindY, me->m_homebindZ, me->GetOrientation());
        handler->SendSysMessage("|cff38bdf8[独立家园]|r 已传送回炉石绑定点。");
        return true;
    }

    static bool HandleHouseCommand(ChatHandler* handler, Optional<std::string> keyOpt)
    {
        Player* me = nullptr;
        if (!Gate(handler, me))
            return true;

        if (!keyOpt || keyOpt->empty())
        {
            handler->SendSysMessage("可选主房外壳：redridge(阳光红脊农舍) / twostory(双层领主木屋) / northrend(诺森德原木别墅) / chapel(光耀星穹礼堂) / druid(翡翠德鲁伊高塔) / orc(兽人氏族议事厅) / tauren(草原德鲁伊大帐) / stable(红脊骏马马厩) / none(无主房)");
            return true;
        }

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Homestead& home = EnsureHomesteadLocked(me->GetSession()->GetAccountId());
        Map* map = IsPlayerInOwnHomestead(me) ? me->GetMap() : nullptr;

        std::string msg;
        SwitchHouseLocked(home, map, *keyOpt, msg);
        handler->PSendSysMessage("|cff38bdf8[独立家园]|r {}", msg);
        DescribeHomestead(handler, home);
        return true;
    }

    static bool HandlePlotCommand(ChatHandler* handler, Optional<std::string> keyOpt)
    {
        Player* me = nullptr;
        if (!Gate(handler, me))
            return true;

        if (!keyOpt || keyOpt->empty())
        {
            handler->SendSysMessage("可选风景地块：verdant(翠绿原野·阳光谷地) / forest(翡翠森林·林间高地)");
            return true;
        }

        std::string const key = ToLowerStr(*keyOpt);
        PlotDef const* newPlot = nullptr;
        for (PlotDef const& p : g_plots)
            if (key == p.key)
                newPlot = &p;
        if (!newPlot)
        {
            handler->SendSysMessage("未找到该地块，可选：verdant / forest");
            return true;
        }

        bool inOwnHome = IsPlayerInOwnHomestead(me);
        {
            std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
            Homestead& home = EnsureHomesteadLocked(me->GetSession()->GetAccountId());
            if (home.plotKey == newPlot->key)
            {
                handler->PSendSysMessage("|cff38bdf8[独立家园]|r 当前地块已经是【{}】。", newPlot->nameZh);
                return true;
            }

            PlotDef const* oldPlot = FindPlot(home.plotKey);
            float const dx = newPlot->cx - oldPlot->cx;
            float const dy = newPlot->cy - oldPlot->cy;
            float const dz = newPlot->cz - oldPlot->cz;

            Map* map = inOwnHome ? me->GetMap() : nullptr;
            for (HomesteadObject& obj : home.objects)
            {
                if (map)
                    DespawnHomeGoInMap(map, obj.id);
                obj.x += dx;
                obj.y += dy;
                obj.z += dz;
            }
            home.plotKey = newPlot->key;

            CharacterDatabase.Execute(
                "UPDATE mod_warband_homestead SET plot_key = '{}' WHERE account_id = {}",
                newPlot->key, home.accountId);
            CharacterDatabase.Execute(
                "UPDATE mod_warband_homestead_object SET pos_x = pos_x + {:.4f}, pos_y = pos_y + {:.4f}, pos_z = pos_z + {:.4f} WHERE account_id = {}",
                dx, dy, dz, home.accountId);

            if (map)
                MaterialiseHomesteadLocked(home, map);

            handler->PSendSysMessage("|cff38bdf8[独立家园]|r 已切换地块至【{}】，所有建筑与家具已整体迁移！", newPlot->nameZh);
            DescribeHomestead(handler, home);
        }

        if (inOwnHome)
            me->NearTeleportTo(newPlot->cx + HOME_SPAWN_OFFSET_X, newPlot->cy, newPlot->cz, newPlot->co);
        return true;
    }

    static bool HandlePrivacyCommand(ChatHandler* handler, Optional<std::string> privOpt)
    {
        Player* me = nullptr;
        if (!Gate(handler, me))
            return true;

        if (!privOpt || privOpt->empty())
        {
            handler->SendSysMessage("用法：.home privacy <public|party|guild|private>");
            return true;
        }

        std::string const p = ToLowerStr(*privOpt);
        uint8 val = HOME_PRIV_PUBLIC;
        if (p == "public" || p == "公开")       val = HOME_PRIV_PUBLIC;
        else if (p == "party" || p == "小队")   val = HOME_PRIV_PARTY;
        else if (p == "guild" || p == "公会")   val = HOME_PRIV_GUILD;
        else if (p == "private" || p == "私有") val = HOME_PRIV_PRIVATE;
        else
        {
            handler->SendSysMessage("无效权限，可选：public / party / guild / private");
            return true;
        }

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Homestead& home = EnsureHomesteadLocked(me->GetSession()->GetAccountId());
        home.privacy = val;
        CharacterDatabase.Execute(
            "UPDATE mod_warband_homestead SET privacy = {} WHERE account_id = {}",
            val, home.accountId);
        handler->PSendSysMessage("|cff38bdf8[独立家园]|r 访问权限已更新为：【{}】。", PrivacyNameZh(val));
        DescribeHomestead(handler, home);
        return true;
    }

    static bool HandleGreetingCommand(ChatHandler* handler, Tail text)
    {
        Player* me = nullptr;
        if (!Gate(handler, me))
            return true;

        std::string msg = std::string(text);
        if (msg.size() > 200)
            msg = msg.substr(0, 200);

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Homestead& home = EnsureHomesteadLocked(me->GetSession()->GetAccountId());
        home.greeting = msg;
        CharacterDatabase.Execute(
            "UPDATE mod_warband_homestead SET greeting = '{}' WHERE account_id = {}",
            EscapeSql(msg), home.accountId);
        handler->SendSysMessage(msg.empty()
            ? "|cff38bdf8[独立家园]|r 已清空访客欢迎语。"
            : "|cff38bdf8[独立家园]|r 访客欢迎语已更新。");
        return true;
    }

    static bool HandleVisitCommand(ChatHandler* handler, Optional<std::string> targetOpt)
    {
        Player* me = nullptr;
        if (!Gate(handler, me))
            return true;

        if (!targetOpt || targetOpt->empty())
        {
            handler->SendSysMessage("用法：.home visit <好友角色名>");
            return true;
        }

        std::string targetName = *targetOpt;
        uint32 targetAcc = 0;

        if (Player* online = ObjectAccessor::FindPlayerByName(targetName, true))
        {
            if (online->GetSession())
                targetAcc = online->GetSession()->GetAccountId();
        }
        else if (QueryResult r = CharacterDatabase.Query(
                     "SELECT account FROM characters WHERE name = '{}' LIMIT 1", EscapeSql(targetName)))
        {
            targetAcc = r->Fetch()[0].Get<uint32>();
        }

        if (!targetAcc)
        {
            handler->PSendSysMessage("|cffff5555[独立家园]|r 未找到角色「{}」。", targetName);
            return true;
        }

        std::string err;
        if (!TeleportToHomestead(me, targetAcc, err))
            handler->PSendSysMessage("|cffff5555[独立家园]|r {}", err);
        return true;
    }

    static bool HandleAltsCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me))
            return true;

#if !defined(MOD_PLAYERBOTS)
        handler->SendSysMessage("召回小号功能需要启用 mod-playerbots。");
        return true;
#else
        if (!IsPlayerInOwnHomestead(me))
        {
            handler->SendSysMessage("请先进入你的个人独立家园（.home go）。");
            return true;
        }

        uint32 const accountId = me->GetSession()->GetAccountId();
        TeamId const ownerTeam = me->GetTeamId();
        PlotDef const* plot = nullptr;
        {
            std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
            Homestead& home = EnsureHomesteadLocked(accountId);
            plot = FindPlot(home.plotKey);
        }

        uint32 woken = 0;
        if (QueryResult r = CharacterDatabase.Query(
                "SELECT name, race FROM characters WHERE account = {} AND guid <> {} AND deleteInfos_Account IS NULL",
                accountId, me->GetGUID().GetCounter()))
        {
            uint32 slot = 0;
            do
            {
                Field* f = r->Fetch();
                if (Player::TeamIdForRace(f[1].Get<uint8>()) != ownerTeam)
                    continue;
                std::string const name = f[0].Get<std::string>();
                if (!ObjectAccessor::FindPlayerByName(name, true))
                    ChatHandler(me->GetSession()).ParseCommands(".playerbots bot add " + name);
                if (Player* alt = ObjectAccessor::FindPlayerByName(name, true))
                {
                    float const angle = (2.0f * float(M_PI) * float(slot)) / float(HOME_MAX_ALTS);
                    float const ax = plot->cx + HOME_SPAWN_OFFSET_X + std::cos(angle) * HOME_ALT_RING;
                    float const ay = plot->cy + std::sin(angle) * HOME_ALT_RING;
                    alt->SetForcedInstanceId(HOMESTEAD_MAP_ID, me->GetMap()->GetInstanceId());
                    alt->TeleportTo(HOMESTEAD_MAP_ID, ax, ay, plot->cz, std::atan2(plot->cy - ay, plot->cx - ax));
                    if (PlayerbotAI* botAI = sPlayerbotsMgr.GetPlayerbotAI(alt))
                        botAI->ChangeStrategy("-follow", BOT_STATE_NON_COMBAT);
                    ++slot;
                    ++woken;
                }
                if (slot >= HOME_MAX_ALTS)
                    break;
            } while (r->NextRow());
        }

        handler->PSendSysMessage("|cff38bdf8[独立家园]|r 已尝试唤回 {} 名账号小号（若刚唤醒离线小号，请几秒后再点一次）。", woken);
        return true;
#endif
    }

    static bool HandleBpListCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me))
            return true;

        uint32 const acc = me->GetSession()->GetAccountId();
        QueryResult r = CharacterDatabase.Query(
            "SELECT name, plot_key, house_key FROM mod_warband_homestead_blueprint WHERE account_id = {} ORDER BY updated_at DESC", acc);
        if (!r)
        {
            handler->SendSysMessage("|cff38bdf8[家园蓝图]|r 你还没有保存任何装修蓝图。使用 |cffffff00.home bp save <名称>|r 保存当前布置。");
            return true;
        }

        std::string names;
        uint32 count = 0;
        do
        {
            Field* f = r->Fetch();
            if (count > 0) names += "、";
            names += f[0].Get<std::string>();
            ++count;
        } while (r->NextRow());

        handler->PSendSysMessage("|cff38bdf8[家园蓝图]|r 已保存 {} / {} 套：{}", count, HOMESTEAD_MAX_BLUEPRINTS, names);
        return true;
    }

    static bool HandleBpSaveCommand(ChatHandler* handler, Tail rawName)
    {
        Player* me = nullptr;
        if (!Gate(handler, me))
            return true;

        std::string name = std::string(rawName);
        while (!name.empty() && std::isspace(static_cast<unsigned char>(name.front()))) name.erase(name.begin());
        while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) name.pop_back();
        if (name.empty() || name.size() > 48)
        {
            handler->SendSysMessage("请输入有效的蓝图名称（1~48 字节）。");
            return true;
        }

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        uint32 const acc = me->GetSession()->GetAccountId();
        Homestead& home = EnsureHomesteadLocked(acc);

        std::string const escName = EscapeSql(name);
        bool exists = CharacterDatabase.Query(
            "SELECT 1 FROM mod_warband_homestead_blueprint WHERE account_id = {} AND name = {} LIMIT 1",
            acc, "'" + escName + "'") != nullptr;

        if (!exists && GetBlueprintCount(acc) >= HOMESTEAD_MAX_BLUEPRINTS)
        {
            handler->PSendSysMessage("|cffff5555[家园蓝图]|r 蓝图数量已达上限（{} 套），请先删除旧蓝图或覆盖同名蓝图。", HOMESTEAD_MAX_BLUEPRINTS);
            return true;
        }

        std::string const payload = BuildBlueprintPayloadLocked(home);
        CharacterDatabase.Execute(
            "REPLACE INTO mod_warband_homestead_blueprint (account_id, name, plot_key, house_key, payload) "
            "VALUES ({}, '{}', '{}', '{}', '{}')",
            acc, escName, home.plotKey, home.houseKey, EscapeSql(payload));

        handler->PSendSysMessage("|cff38bdf8[家园蓝图]|r 已保存蓝图「{}」（包含 {} 件建筑与家具）。", name, home.objects.size());
        return true;
    }

    static bool HandleBpLoadCommand(ChatHandler* handler, Tail rawName)
    {
        Player* me = nullptr;
        if (!Gate(handler, me))
            return true;

        std::string name = std::string(rawName);
        while (!name.empty() && std::isspace(static_cast<unsigned char>(name.front()))) name.erase(name.begin());
        while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) name.pop_back();
        if (name.empty())
        {
            handler->SendSysMessage("用法：.home bp load <蓝图名称>");
            return true;
        }

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        uint32 const acc = me->GetSession()->GetAccountId();
        QueryResult r = CharacterDatabase.Query(
            "SELECT house_key, payload FROM mod_warband_homestead_blueprint WHERE account_id = {} AND name = '{}' LIMIT 1",
            acc, EscapeSql(name));
        if (!r)
        {
            handler->PSendSysMessage("|cffff5555[家园蓝图]|r 未找到蓝图「{}」。", name);
            return true;
        }

        Field* f = r->Fetch();
        std::string const bpHouse = f[0].Get<std::string>();
        std::string const payload = f[1].Get<std::string>();

        Homestead& home = EnsureHomesteadLocked(acc);
        Map* map = IsPlayerInOwnHomestead(me) ? me->GetMap() : nullptr;
        PlotDef const* plot = FindPlot(home.plotKey);

        ClearAllHomeObjectsLocked(home, map);

        uint32 restored = 0;
        std::istringstream iss(payload);
        std::string item;
        uint32 const maxP = g_homeMaxProps.load();
        while (std::getline(iss, item, ';'))
        {
            if (item.empty() || (maxP && restored >= maxP))
                continue;
            uint32 entry = 0, isHouseInt = 0;
            float dx = 0.0f, dy = 0.0f, dz = 0.0f, o = 0.0f, sc = 1.0f;
            if (sscanf(item.c_str(), "%u,%f,%f,%f,%f,%f,%u", &entry, &dx, &dy, &dz, &o, &sc, &isHouseInt) != 7)
                continue;
            if (!sObjectMgr->GetGameObjectTemplate(entry))
                continue;
            bool const isHouse = (isHouseInt != 0);
            float const x = plot->cx + dx;
            float const y = plot->cy + dy;
            float const z = plot->cz + dz;
            uint64 const nid = InsertHomesteadObjDb(acc, entry, x, y, z, o, std::clamp(sc, 0.1f, 5.0f), isHouse);
            if (nid)
            {
                home.objects.push_back({ nid, acc, entry, x, y, z, o, std::clamp(sc, 0.1f, 5.0f), isHouse });
                if (isHouse && home.houseObjId == 0)
                    home.houseObjId = nid;
                ++restored;
            }
        }

        home.houseKey = bpHouse;
        CharacterDatabase.Execute(
            "UPDATE mod_warband_homestead SET house_key = '{}', house_obj_id = {} WHERE account_id = {}",
            EscapeSql(bpHouse), home.houseObjId, acc);

        if (map)
            MaterialiseHomesteadLocked(home, map);

        handler->PSendSysMessage("|cff38bdf8[家园蓝图]|r 已还原蓝图「{}」，共恢复 {} 件建筑与家具！", name, restored);
        DescribeHomestead(handler, home);
        return true;
    }

    static bool HandleBpDelCommand(ChatHandler* handler, Tail rawName)
    {
        Player* me = nullptr;
        if (!Gate(handler, me))
            return true;

        std::string name = std::string(rawName);
        while (!name.empty() && std::isspace(static_cast<unsigned char>(name.front()))) name.erase(name.begin());
        while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) name.pop_back();
        if (name.empty())
        {
            handler->SendSysMessage("用法：.home bp del <蓝图名称>");
            return true;
        }

        uint32 const acc = me->GetSession()->GetAccountId();
        CharacterDatabase.Execute(
            "DELETE FROM mod_warband_homestead_blueprint WHERE account_id = {} AND name = '{}'",
            acc, EscapeSql(name));
        handler->PSendSysMessage("|cff38bdf8[家园蓝图]|r 已删除蓝图「{}」。", name);
        return true;
    }
};

void AddWarbandHomesteadScripts()
{
    new WarbandHomesteadMapScript();
    new WarbandHomesteadWorldScript();
    new WarbandHomesteadCommand();
}
