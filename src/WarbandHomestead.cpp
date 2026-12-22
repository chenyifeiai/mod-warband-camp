/*
 * Warband Homestead — Personal Independent Instanced Housing (Map 169)
 * Phase 1 + Phase 2 (Soulcore 7.x)
 *
 * - Native Emerald Dream (Map 169, InstanceType=2, allowMount=1) with forced instance IDs.
 * - Zero client MPQ patches required.
 * - Phase 1: 8 enterable WMO house shells, 2 sunny plots, 90yd estate, GOMove 3D bridge,
 *            up to 5 relative-coordinate blueprints, privacy & offline friend visits, alt gathering.
 * - Phase 2: Trophy-driven Homestead Level (Lv.1->Lv.4), Starlight Mount Stable (spawns
 *            real 3D models of learned classic & 320 high-version mounts), 5 functional
 *            facilities (Steward, Guestbook, Reforger, Portal to cities + Isle of Giants,
 *            Transmog vendors), guestbook comments, likes & Top-5 realm ranking.
 */

#include "WarbandHomestead.h"
#include "WarbandCamp.h"
#include "GOMove.h"

#include "ScriptMgr.h"
#include "AllMapScript.h"
#include "Chat.h"
#include "CommandScript.h"
#include "Configuration/Config.h"
#include "Creature.h"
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
#include "ScriptedGossip.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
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
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace Acore::ChatCommands;

namespace
{
    using namespace WarbandHomestead;

    std::atomic<bool>   g_homeEnabled{true};
    std::atomic<uint32> g_homeMaxProps{HOMESTEAD_DEFAULT_MAX_PROPS};
    std::atomic<uint32> g_homeMapId{HOMESTEAD_DEFAULT_MAP_ID};

    constexpr uint32 DEFAULT_CAMPFIRE_ENTRY   = 182059;
    constexpr uint32 NPC_MOUNT_DISPLAY_ENTRY  = 990250;
    constexpr uint32 NPC_PORTAL_STONE_ENTRY   = 990251;
    constexpr uint32 NPC_GUESTBOOK_ENTRY      = 990252;
    constexpr uint32 NPC_STEWARD_ENTRY        = 990103;
    constexpr uint32 NPC_REFORGER_ENTRY       = 200004;
    constexpr uint32 NPC_TRANSMOG_WEAPONS     = 990010;
    constexpr uint32 NPC_TRANSMOG_CLOTH       = 990011;
    constexpr uint32 NPC_TRANSMOG_LEATHER     = 990013;
    constexpr uint32 NPC_TRANSMOG_MAIL        = 990015;
    constexpr uint32 NPC_TRANSMOG_PLATE       = 990017;

    constexpr uint32 TEXT_MOUNT_DISPLAY = 990250;
    constexpr uint32 TEXT_PORTAL_STONE  = 990251;
    constexpr uint32 TEXT_GUESTBOOK     = 990252;

    constexpr float  HOME_SPAWN_OFFSET_X = -18.0f;
    constexpr float  HOME_ALT_RING       = 8.0f;
    constexpr uint32 HOME_MAX_ALTS       = 8;

    enum HomePrivacy : uint8
    {
        HOME_PRIV_PUBLIC  = 0,
        HOME_PRIV_PARTY   = 1,
        HOME_PRIV_GUILD   = 2,
        HOME_PRIV_PRIVATE = 3
    };

    struct PlotDef
    {
        std::string key;
        std::string nameZh;
        float cx, cy, cz, co;
    };

    std::vector<PlotDef> const g_defaultPlots =
    {
        { "verdant", "暗月小岛·阳光平地", -4350.00f, 6250.00f, 13.22f, 0.0f },
        { "forest",  "暗月小岛·中央广场", -4150.00f, 6283.33f, 13.20f, 0.0f },
    };
    std::vector<PlotDef> g_plots = g_defaultPlots;

    struct HouseDef
    {
        char const* key;
        uint32 entry;
        char const* nameZh;
        float zOffset;
    };

    HouseDef const g_houses[] =
    {
        { "redridge",  990201, "阳光红脊农舍",   -3.65f },
        { "twostory",  990202, "双层领主木屋",   +0.55f },
        { "northrend", 990203, "诺森德原木别墅", -1.80f },
        { "chapel",    990204, "光耀星穹礼堂",   -0.35f },
        { "druid",     990205, "翡翠德鲁伊高塔",  0.00f },
        { "orc",       990206, "兽人氏族议事厅",  0.00f },
        { "tauren",    990207, "草原德鲁伊大帐",  0.00f },
        { "stable",    990208, "红脊骏马马厩",   -0.80f },
    };

    struct LevelTier
    {
        uint8 level;
        char const* titleZh;
        uint32 maxProps;
        uint32 maxMounts;
        uint32 reqProps;
        uint32 reqMounts;
        uint32 reqAchieves;
    };

    LevelTier const g_levelTiers[] =
    {
        { 1, "荒野营地", 400,  3,  0,  0,  0 },
        { 2, "远征哨所", 500,  5, 15, 10, 15 },
        { 3, "星穹庄园", 650,  8, 40, 25, 40 },
        { 4, "传奇领地", 800, 12, 80, 50, 80 },
    };

    struct FacilityDef
    {
        char const* key;
        uint32 entry;
        uint8 minLevel;
        char const* nameZh;
    };

    FacilityDef const g_facilities[] =
    {
        { "steward",          NPC_STEWARD_ENTRY,    1, "领地管家" },
        { "guestbook",        NPC_GUESTBOOK_ENTRY,  1, "访客留言执事" },
        { "reforger",         NPC_REFORGER_ENTRY,   2, "铁匠重铸大师" },
        { "portal",           NPC_PORTAL_STONE_ENTRY, 2, "星穹传送使" },
        { "transmog",         NPC_TRANSMOG_WEAPONS, 2, "武器盾牌披风幻化官" },
        { "transmog-cloth",   NPC_TRANSMOG_CLOTH,   2, "布甲幻化典藏官" },
        { "transmog-leather", NPC_TRANSMOG_LEATHER, 2, "皮甲幻化典藏官" },
        { "transmog-mail",    NPC_TRANSMOG_MAIL,    2, "锁甲幻化典藏官" },
        { "transmog-plate",   NPC_TRANSMOG_PLATE,   2, "板甲幻化典藏官" },
    };

    LevelTier const& GetTier(uint8 lvl)
    {
        for (size_t i = std::size(g_levelTiers); i > 0; --i)
            if (lvl >= g_levelTiers[i - 1].level)
                return g_levelTiers[i - 1];
        return g_levelTiers[0];
    }

    std::recursive_mutex g_homeMutex;

    PlotDef FindPlot(std::string const& key)
    {
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        if (g_plots.empty())
            return g_defaultPlots[0];
        for (PlotDef const& p : g_plots)
            if (key == p.key)
                return p;
        return g_plots[0];
    }

    Optional<PlotDef> FindPlotExact(std::string const& key)
    {
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        for (PlotDef const& p : g_plots)
            if (key == p.key)
                return p;
        return std::nullopt;
    }

    std::string FormatPlotListZh()
    {
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        std::ostringstream oss;
        for (size_t i = 0; i < g_plots.size(); ++i)
        {
            if (i > 0) oss << " / ";
            oss << g_plots[i].key << "(" << g_plots[i].nameZh << ")";
        }
        return oss.str();
    }

    HouseDef const* FindHouse(std::string const& key)
    {
        for (HouseDef const& h : g_houses)
            if (key == h.key)
                return &h;
        return nullptr;
    }

    FacilityDef const* FindFacility(std::string const& key)
    {
        for (FacilityDef const& f : g_facilities)
            if (key == f.key)
                return &f;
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

    std::string TrimStr(std::string s)
    {
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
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

    struct HomesteadMount
    {
        uint64 id = 0;
        uint32 accountId = 0;
        uint32 spellId = 0;
        uint32 displayId = 0;
        std::string name;
        float x = 0.0f, y = 0.0f, z = 0.0f, o = 0.0f;
        float scale = 1.0f;
    };

    struct HomesteadFacility
    {
        std::string key;
        uint32 entry = 0;
        float x = 0.0f, y = 0.0f, z = 0.0f, o = 0.0f;
    };

    struct Homestead
    {
        uint32 accountId = 0;
        std::string plotKey = "verdant";
        std::string houseKey = "redridge";
        uint64 houseObjId = 0;
        uint8 level = 1;
        uint8 privacy = HOME_PRIV_PUBLIC;
        std::string greeting;
        uint32 lastActive = 0;
        std::vector<HomesteadObject> objects;
        std::vector<HomesteadMount> mounts;
        std::vector<HomesteadFacility> facilities;
    };

    struct LearnedMountInfo
    {
        uint32 spellId = 0;
        uint32 displayId = 0;
        std::string name;
    };

    struct LiveMountMeta
    {
        uint64 mountId = 0;
        uint32 ownerAccount = 0;
    };

    std::unordered_map<uint32, Homestead> g_homesteads;
    std::unordered_map<uint32, uint32> g_ownerToInstance;
    std::unordered_map<uint32, uint32> g_instanceToOwner;
    std::unordered_map<uint32, std::unordered_map<uint64, ObjectGuid>> g_liveByInstance;
    std::unordered_map<ObjectGuid, uint64> g_guidToHomeObjId;
    // Live creatures per instance (mounts + facilities)
    std::unordered_map<uint32, std::unordered_map<uint64, ObjectGuid>> g_liveMountsByInst;
    std::unordered_map<ObjectGuid, LiveMountMeta> g_guidToMountMeta;
    std::unordered_map<uint32, std::unordered_map<std::string, ObjectGuid>> g_liveFacilitiesByInst;
    std::unordered_map<ObjectGuid, uint32> g_playerRestFlag;
    std::unordered_map<ObjectGuid, uint32> g_lastGreetedHomeOwner;
    // Temp top-5 list cache per player GUID for guestbook gossip click-to-visit
    std::unordered_map<ObjectGuid, std::vector<uint32>> g_guestbookTopCache;

    std::string GetOwnerName(uint32 accountId)
    {
        if (QueryResult r = CharacterDatabase.Query(
                "SELECT name FROM characters WHERE account = {} ORDER BY logout_time DESC LIMIT 1", accountId))
            return r->Fetch()[0].Get<std::string>();
        return "未知领主";
    }

    uint32 GetLikeCount(uint32 ownerAccount)
    {
        if (QueryResult r = CharacterDatabase.Query(
                "SELECT COUNT(*) FROM mod_warband_homestead_like WHERE owner_account = {}", ownerAccount))
            return static_cast<uint32>(r->Fetch()[0].Get<uint64>());
        return 0;
    }

    // Extract mount displayId & name from a spellId if it is SPELL_AURA_MOUNTED
    bool ExtractMountFromSpell(uint32 spellId, LearnedMountInfo& out)
    {
        SpellInfo const* sInfo = sSpellMgr->GetSpellInfo(spellId);
        if (!sInfo)
            return false;

        uint32 creatureEntry = 0;
        for (SpellEffectInfo const& eff : sInfo->GetEffects())
        {
            if (eff.ApplyAuraName == SPELL_AURA_MOUNTED && eff.MiscValue > 0)
            {
                creatureEntry = static_cast<uint32>(eff.MiscValue);
                break;
            }
        }
        if (!creatureEntry)
            return false;

        CreatureTemplate const* ctpl = sObjectMgr->GetCreatureTemplate(creatureEntry);
        if (!ctpl)
            return false;

        CreatureModel const* model = ctpl->GetFirstValidModel();
        if (!model || !model->CreatureDisplayID)
            return false;

        std::string nm;
        if (sInfo->SpellName[LOCALE_zhCN] && sInfo->SpellName[LOCALE_zhCN][0] != '\0')
            nm = sInfo->SpellName[LOCALE_zhCN];
        else if (sInfo->SpellName[LOCALE_enUS] && sInfo->SpellName[LOCALE_enUS][0] != '\0')
            nm = sInfo->SpellName[LOCALE_enUS];
        else
            nm = ctpl->Name;

        out.spellId = spellId;
        out.displayId = model->CreatureDisplayID;
        out.name = nm;
        return true;
    }

    std::vector<LearnedMountInfo> CollectAccountMounts(Player* player, uint32 accountId)
    {
        std::unordered_set<uint32> seenSpells;
        std::vector<LearnedMountInfo> results;

        auto tryAdd = [&](uint32 spellId)
        {
            if (!seenSpells.insert(spellId).second)
                return;
            LearnedMountInfo info;
            if (ExtractMountFromSpell(spellId, info))
                results.push_back(std::move(info));
        };

        if (player && player->GetSession() && player->GetSession()->GetAccountId() == accountId)
        {
            for (auto const& [spellId, ps] : player->GetSpellMap())
                if (ps && ps->State != PLAYERSPELL_REMOVED && ps->Active)
                    tryAdd(spellId);
        }

        if (QueryResult r = CharacterDatabase.Query(
                "SELECT DISTINCT cs.spell FROM character_spell cs "
                "JOIN characters c ON c.guid = cs.guid "
                "WHERE c.account = {}", accountId))
        {
            do
            {
                tryAdd(r->Fetch()[0].Get<uint32>());
            } while (r->NextRow());
        }

        std::sort(results.begin(), results.end(),
            [](LearnedMountInfo const& a, LearnedMountInfo const& b) { return a.spellId > b.spellId; });
        return results;
    }

    struct ProgressSnapshot
    {
        uint32 props = 0;
        uint32 mounts = 0;
        uint32 achieves = 0;
        uint8 newLevel = 1;
    };

    ProgressSnapshot RefreshHomesteadLevelLocked(Homestead& home, Player* onlineOwner)
    {
        ProgressSnapshot snap;
        snap.props = static_cast<uint32>(home.objects.size());

        auto mountList = CollectAccountMounts(onlineOwner, home.accountId);
        snap.mounts = static_cast<uint32>(mountList.size());

        if (QueryResult r = CharacterDatabase.Query(
                "SELECT COUNT(DISTINCT ca.achievement) FROM character_achievement ca "
                "JOIN characters c ON c.guid = ca.guid WHERE c.account = {}", home.accountId))
            snap.achieves = static_cast<uint32>(r->Fetch()[0].Get<uint64>());

        uint8 best = home.level;
        for (LevelTier const& t : g_levelTiers)
        {
            if (snap.props >= t.reqProps || snap.mounts >= t.reqMounts || snap.achieves >= t.reqAchieves)
                if (t.level > best)
                    best = t.level;
        }
        snap.newLevel = best;
        if (best > home.level)
        {
            home.level = best;
            CharacterDatabase.Execute(
                "UPDATE mod_warband_homestead SET level = {} WHERE account_id = {}",
                best, home.accountId);
        }
        return snap;
    }

    uint32 GetEffectiveMaxProps(Homestead const& home)
    {
        uint32 const tierCap = GetTier(home.level).maxProps;
        uint32 const cfgCap = g_homeMaxProps.load();
        return std::max(tierCap, cfgCap);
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
                    if (Player* m = itr->GetSource())
                        if (m->GetSession() && m->GetSession()->GetAccountId() == home.accountId)
                            return true;
            }
            return false;
        }

        if (home.privacy == HOME_PRIV_GUILD)
        {
            uint32 const guildId = visitor->GetGuildId();
            if (!guildId)
                return false;
            return CharacterDatabase.Query(
                "SELECT 1 FROM characters WHERE account = {} AND guildid = {} LIMIT 1",
                home.accountId, guildId) != nullptr;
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
        h.lastActive = uint32(time(nullptr));

        if (QueryResult r = CharacterDatabase.Query(
                "SELECT plot_key, house_key, house_obj_id, level, privacy, greeting, last_active "
                "FROM mod_warband_homestead WHERE account_id = {}", accountId))
        {
            Field* f = r->Fetch();
            h.plotKey = f[0].Get<std::string>();
            h.houseKey = f[1].Get<std::string>();
            h.houseObjId = f[2].Get<uint64>();
            h.level = std::max<uint8>(1, f[3].Get<uint8>());
            h.privacy = f[4].Get<uint8>();
            h.greeting = f[5].Get<std::string>();
            h.lastActive = f[6].Get<uint32>();
        }
        else
        {
            CharacterDatabase.DirectExecute(
                "INSERT IGNORE INTO mod_warband_homestead "
                "(account_id, plot_key, house_key, house_obj_id, level, privacy, greeting, last_active) "
                "VALUES ({}, 'verdant', 'redridge', 0, 1, 0, '', {})",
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

        if (QueryResult rm = CharacterDatabase.Query(
                "SELECT id, spell_id, display_id, mount_name, pos_x, pos_y, pos_z, orientation, scale "
                "FROM mod_warband_homestead_mount WHERE account_id = {} ORDER BY id", accountId))
        {
            do
            {
                Field* f = rm->Fetch();
                HomesteadMount m;
                m.id = f[0].Get<uint64>();
                m.accountId = accountId;
                m.spellId = f[1].Get<uint32>();
                m.displayId = f[2].Get<uint32>();
                m.name = f[3].Get<std::string>();
                m.x = f[4].Get<float>();
                m.y = f[5].Get<float>();
                m.z = f[6].Get<float>();
                m.o = f[7].Get<float>();
                m.scale = f[8].IsNull() ? 1.0f : f[8].Get<float>();
                h.mounts.push_back(std::move(m));
            } while (rm->NextRow());
        }

        if (QueryResult rf = CharacterDatabase.Query(
                "SELECT facility_key, entry, pos_x, pos_y, pos_z, orientation "
                "FROM mod_warband_homestead_facility WHERE account_id = {}", accountId))
        {
            do
            {
                Field* f = rf->Fetch();
                HomesteadFacility fac;
                fac.key = f[0].Get<std::string>();
                fac.entry = f[1].Get<uint32>();
                fac.x = f[2].Get<float>();
                fac.y = f[3].Get<float>();
                fac.z = f[4].Get<float>();
                fac.o = f[5].Get<float>();
                h.facilities.push_back(std::move(fac));
            } while (rf->NextRow());
        }

        auto [insIt, _] = g_homesteads.emplace(accountId, std::move(h));
        return insIt->second;
    }

    ObjectGuid SpawnHomeGo(Map* map, uint32 entry, float x, float y, float z, float o, float scale)
    {
        if (!map || !sObjectMgr->GetGameObjectTemplate(entry))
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

    ObjectGuid SpawnHomeCreature(Map* map, uint32 entry, float x, float y, float z, float o, uint32 overrideDisplayId = 0, float scale = 1.0f)
    {
        if (!map || !sObjectMgr->GetCreatureTemplate(entry))
            return ObjectGuid::Empty;

        Creature* cr = new Creature();
        ObjectGuid::LowType const guidLow = map->GenerateLowGuid<HighGuid::Unit>();
        if (!cr->Create(guidLow, map, PHASEMASK_NORMAL, entry, 0, x, y, z, o))
        {
            delete cr;
            return ObjectGuid::Empty;
        }

        if (overrideDisplayId > 0)
        {
            cr->SetDisplayId(overrideDisplayId);
            cr->SetNativeDisplayId(overrideDisplayId);
        }
        if (scale > 0.0f && std::fabs(scale - 1.0f) > 0.001f)
            cr->SetObjectScale(scale);

        cr->SetRespawnTime(0);
        if (!map->AddToMap(cr))
        {
            delete cr;
            return ObjectGuid::Empty;
        }
        return cr->GetGUID();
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
        if (!map) return;
        auto instIt = g_liveByInstance.find(map->GetInstanceId());
        if (instIt == g_liveByInstance.end()) return;
        auto objIt = instIt->second.find(objId);
        if (objIt == instIt->second.end()) return;

        ObjectGuid const guid = objIt->second;
        instIt->second.erase(objIt);
        g_guidToHomeObjId.erase(guid);
        if (GameObject* go = map->GetGameObject(guid))
        {
            go->SetRespawnTime(0);
            go->Delete();
        }
    }

    void DespawnMountInMap(Map* map, uint64 mountId)
    {
        if (!map) return;
        auto instIt = g_liveMountsByInst.find(map->GetInstanceId());
        if (instIt == g_liveMountsByInst.end()) return;
        auto mIt = instIt->second.find(mountId);
        if (mIt == instIt->second.end()) return;

        ObjectGuid const guid = mIt->second;
        instIt->second.erase(mIt);
        g_guidToMountMeta.erase(guid);
        if (Creature* cr = map->GetCreature(guid))
        {
            cr->SetRespawnTime(0);
            cr->DespawnOrUnsummon();
        }
    }

    void DespawnFacilityInMap(Map* map, std::string const& key)
    {
        if (!map) return;
        auto instIt = g_liveFacilitiesByInst.find(map->GetInstanceId());
        if (instIt == g_liveFacilitiesByInst.end()) return;
        auto fIt = instIt->second.find(key);
        if (fIt == instIt->second.end()) return;

        ObjectGuid const guid = fIt->second;
        instIt->second.erase(fIt);
        if (Creature* cr = map->GetCreature(guid))
        {
            cr->SetRespawnTime(0);
            cr->DespawnOrUnsummon();
        }
    }

    void UpsertFacilityLocked(Homestead& home, Map* map, FacilityDef const& def, float x, float y, float z, float o)
    {
        if (map)
            DespawnFacilityInMap(map, def.key);

        bool found = false;
        for (HomesteadFacility& f : home.facilities)
        {
            if (f.key == def.key)
            {
                f.entry = def.entry;
                f.x = x; f.y = y; f.z = z; f.o = o;
                found = true;
                break;
            }
        }
        if (!found)
            home.facilities.push_back({ def.key, def.entry, x, y, z, o });

        CharacterDatabase.Execute(
            "REPLACE INTO mod_warband_homestead_facility (account_id, facility_key, entry, pos_x, pos_y, pos_z, orientation) "
            "VALUES ({}, '{}', {}, {:.4f}, {:.4f}, {:.4f}, {:.4f})",
            home.accountId, def.key, def.entry, x, y, z, o);

        if (map)
        {
            ObjectGuid const guid = SpawnHomeCreature(map, def.entry, x, y, z, o);
            if (guid)
                g_liveFacilitiesByInst[map->GetInstanceId()][def.key] = guid;
        }
    }

    void SeedStarterHomesteadLocked(Homestead& home, Map* map)
    {
        if (!home.objects.empty())
            return;

        PlotDef plot = FindPlot(home.plotKey);
        float centerZ = plot.cz;
        if (map)
        {
            float const gz = map->GetHeight(PHASEMASK_NORMAL, plot.cx, plot.cy, plot.cz + 20.0f, true, MAX_FALL_DISTANCE);
            if (gz > INVALID_HEIGHT && std::fabs(gz - plot.cz) < 30.0f)
                centerZ = gz;
        }

        // Starter main house shell
        HouseDef const* house = FindHouse(home.houseKey);
        if (!house) house = &g_houses[0];
        if (sObjectMgr->GetGameObjectTemplate(house->entry))
        {
            float const houseZ = centerZ + house->zOffset;
            uint64 const hid = InsertHomesteadObjDb(home.accountId, house->entry, plot.cx, plot.cy, houseZ, plot.co, 1.0f, true);
            if (hid)
            {
                home.objects.push_back({ hid, home.accountId, house->entry, plot.cx, plot.cy, houseZ, plot.co, 1.0f, true });
                home.houseKey = house->key;
                home.houseObjId = hid;
                CharacterDatabase.Execute(
                    "UPDATE mod_warband_homestead SET house_key = '{}', house_obj_id = {} WHERE account_id = {}",
                    house->key, hid, home.accountId);
            }
        }

        // Starter front-yard campfire
        if (sObjectMgr->GetGameObjectTemplate(DEFAULT_CAMPFIRE_ENTRY))
        {
            float const fx = plot.cx - 12.0f, fy = plot.cy + 4.0f;
            float fz = centerZ;
            if (map)
            {
                float const gz = map->GetHeight(PHASEMASK_NORMAL, fx, fy, centerZ + 20.0f, true, MAX_FALL_DISTANCE);
                if (gz > INVALID_HEIGHT && std::fabs(gz - centerZ) < 15.0f)
                    fz = gz;
            }
            if (uint64 cid = InsertHomesteadObjDb(home.accountId, DEFAULT_CAMPFIRE_ENTRY, fx, fy, fz, 0.0f, 1.0f, false))
                home.objects.push_back({ cid, home.accountId, DEFAULT_CAMPFIRE_ENTRY, fx, fy, fz, 0.0f, 1.0f, false });
        }

        // Starter Lv.1 Steward & Guestbook chronicler near the entrance
        if (home.facilities.empty())
        {
            if (FacilityDef const* st = FindFacility("steward"))
                UpsertFacilityLocked(home, nullptr, *st, plot.cx - 13.0f, plot.cy - 4.0f, centerZ, 0.0f);
            if (FacilityDef const* gb = FindFacility("guestbook"))
                UpsertFacilityLocked(home, nullptr, *gb, plot.cx - 15.0f, plot.cy + 3.0f, centerZ, 3.14f);
        }
    }

    void MaterialiseHomesteadLocked(Homestead& home, Map* map)
    {
        if (!map) return;
        uint32 const instId = map->GetInstanceId();

        // 1. GameObjects
        auto& liveObjs = g_liveByInstance[instId];
        for (HomesteadObject const& obj : home.objects)
        {
            auto it = liveObjs.find(obj.id);
            if (it != liveObjs.end())
            {
                if (map->GetGameObject(it->second))
                    continue;
                g_guidToHomeObjId.erase(it->second);
                liveObjs.erase(it);
            }
            ObjectGuid const guid = SpawnHomeGo(map, obj.entry, obj.x, obj.y, obj.z, obj.o, obj.scale);
            if (guid)
            {
                liveObjs[obj.id] = guid;
                g_guidToHomeObjId[guid] = obj.id;
            }
        }

        // 2. Displayed Mounts (Starlight Mount Stable)
        auto& liveMounts = g_liveMountsByInst[instId];
        for (HomesteadMount const& m : home.mounts)
        {
            auto it = liveMounts.find(m.id);
            if (it != liveMounts.end())
            {
                if (map->GetCreature(it->second))
                    continue;
                g_guidToMountMeta.erase(it->second);
                liveMounts.erase(it);
            }
            ObjectGuid const guid = SpawnHomeCreature(map, NPC_MOUNT_DISPLAY_ENTRY, m.x, m.y, m.z, m.o, m.displayId, m.scale);
            if (guid)
            {
                liveMounts[m.id] = guid;
                g_guidToMountMeta[guid] = { m.id, home.accountId };
            }
        }

        // 3. Functional Facilities
        auto& liveFacs = g_liveFacilitiesByInst[instId];
        for (HomesteadFacility const& f : home.facilities)
        {
            auto it = liveFacs.find(f.key);
            if (it != liveFacs.end())
            {
                if (map->GetCreature(it->second))
                    continue;
                liveFacs.erase(it);
            }
            ObjectGuid const guid = SpawnHomeCreature(map, f.entry, f.x, f.y, f.z, f.o);
            if (guid)
                liveFacs[f.key] = guid;
        }
    }

    uint32 GetOrReserveInstanceIdLocked(uint32 ownerAccountId)
    {
        auto it = g_ownerToInstance.find(ownerAccountId);
        if (it != g_ownerToInstance.end())
        {
            if (Map* base = sMapMgr->FindBaseMap(GetHomesteadMapId()))
                if (base->Instanceable() && static_cast<MapInstanced*>(base)->FindInstanceMap(it->second))
                    return it->second;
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
        if (!p || p->GetMapId() == GetHomesteadMapId()) return;
        if (p->GetMap() && p->GetMap()->Instanceable()) return;
        if (p->InBattleground() || p->InArena()) return;

        CharacterDatabase.Execute(
            "REPLACE INTO mod_warband_homestead_return (guid, map, pos_x, pos_y, pos_z, orientation, saved_at) "
            "VALUES ({}, {}, {:.4f}, {:.4f}, {:.4f}, {:.4f}, {})",
            p->GetGUID().GetCounter(), p->GetMapId(),
            p->GetPositionX(), p->GetPositionY(), p->GetPositionZ(), p->GetOrientation(),
            uint32(time(nullptr)));
    }

    bool TeleportToHomestead(Player* player, uint32 ownerAccountId, std::string& outError)
    {
        if (!player || !player->GetSession()) { outError = "无效的玩家对象。"; return false; }
        if (player->IsInCombat()) { outError = "战斗中无法传送进出独立家园。"; return false; }
        if (player->HasUnitState(UNIT_STATE_STUNNED | UNIT_STATE_FLEEING | UNIT_STATE_CONFUSED | UNIT_STATE_ROOT))
            { outError = "当前状态无法传送。"; return false; }
        if (!player->IsAlive() || player->HasPlayerFlag(PLAYER_FLAGS_GHOST))
            { outError = "灵魂或死亡状态下无法进入独立家园。"; return false; }
        if (player->InBattleground() || player->InArena() || player->IsSpectator())
            { outError = "战场或竞技场内无法前往独立家园。"; return false; }
        if (player->IsInFlight() || player->IsFalling())
            { outError = "请先落地后再前往独立家园。"; return false; }

        uint32 targetInstId = 0;
        PlotDef plot = g_defaultPlots[0];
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
        player->SetForcedInstanceId(GetHomesteadMapId(), targetInstId);
        if (!player->TeleportTo(GetHomesteadMapId(), plot.cx + HOME_SPAWN_OFFSET_X, plot.cy, plot.cz, plot.co))
        {
            player->ClearForcedInstanceId();
            outError = "传送失败，请稍后重试。";
            return false;
        }
        return true;
    }

    void TeleportPlayerBackFromHome(Player* p)
    {
        if (!p) return;
        uint32 const lowGuid = p->GetGUID().GetCounter();
        if (QueryResult r = CharacterDatabase.Query(
                "SELECT map, pos_x, pos_y, pos_z, orientation FROM mod_warband_homestead_return WHERE guid = {}", lowGuid))
        {
            Field* f = r->Fetch();
            if (p->TeleportTo(f[0].Get<uint32>(), f[1].Get<float>(), f[2].Get<float>(), f[3].Get<float>(), f[4].Get<float>()))
            {
                ChatHandler(p->GetSession()).SendSysMessage("|cff38bdf8[独立家园]|r 已返回大世界。");
                return;
            }
        }
        p->TeleportTo(p->m_homebindMapId, p->m_homebindX, p->m_homebindY, p->m_homebindZ, p->GetOrientation());
        ChatHandler(p->GetSession()).SendSysMessage("|cff38bdf8[独立家园]|r 已传送回炉石绑定点。");
    }

    uint32 GetBlueprintCount(uint32 accountId)
    {
        if (QueryResult r = CharacterDatabase.Query(
                "SELECT COUNT(*) FROM mod_warband_homestead_blueprint WHERE account_id = {}", accountId))
            return static_cast<uint32>(r->Fetch()[0].Get<uint64>());
        return 0;
    }

    uint32 GetHomesteadOwnerOfMapLocked(Map const* map)
    {
        if (!map || map->GetId() != GetHomesteadMapId())
            return 0;
        auto it = g_instanceToOwner.find(map->GetInstanceId());
        return (it != g_instanceToOwner.end()) ? it->second : 0;
    }

    void DescribeHomestead(ChatHandler* handler, Homestead const& h)
    {
        PlotDef plot = FindPlot(h.plotKey);
        HouseDef const* house = FindHouse(h.houseKey);
        LevelTier const& tier = GetTier(h.level);
        char const* houseName = (h.houseKey == "none") ? "无主房" : (house ? house->nameZh : "自定义");
        uint32 const cnt = static_cast<uint32>(h.objects.size());
        uint32 const maxP = GetEffectiveMaxProps(h);
        uint32 const mCnt = static_cast<uint32>(h.mounts.size());
        uint32 const bpCnt = GetBlueprintCount(h.accountId);
        uint32 const likes = GetLikeCount(h.accountId);

        handler->PSendSysMessage(
            "独立家园：Lv.{} {}｜地块【{}】｜主房【{}】｜权限【{}】｜已摆 {} / {} 件｜坐骑 {} / {} 只｜蓝图 {} / {} 套｜获赞 {}",
            tier.level, tier.titleZh, plot.nameZh, houseName, PrivacyNameZh(h.privacy),
            cnt, maxP, mCnt, tier.maxMounts, bpCnt, HOMESTEAD_MAX_BLUEPRINTS, likes);

        if (!h.greeting.empty())
            handler->PSendSysMessage("家园欢迎语：\"|cff00ff00{}|r\"", h.greeting);
    }

    std::string BuildBlueprintPayloadLocked(Homestead const& h)
    {
        PlotDef plot = FindPlot(h.plotKey);
        std::ostringstream oss;
        for (size_t i = 0; i < h.objects.size(); ++i)
        {
            HomesteadObject const& o = h.objects[i];
            if (i > 0) oss << ';';
            oss << o.entry << ',' << (o.x - plot.cx) << ',' << (o.y - plot.cy) << ','
                << (o.z - plot.cz) << ',' << o.o << ',' << o.scale << ',' << (o.isHouse ? 1 : 0);
        }
        return oss.str();
    }

    bool SwitchHouseLocked(Homestead& home, Map* map, std::string const& rawKey, std::string& outMsg)
    {
        std::string const key = ToLowerStr(rawKey);
        PlotDef plot = FindPlot(home.plotKey);

        for (size_t i = 0; i < home.objects.size(); )
        {
            if (home.objects[i].isHouse || (home.houseObjId && home.objects[i].id == home.houseObjId))
            {
                uint64 const oldId = home.objects[i].id;
                if (map) DespawnHomeGoInMap(map, oldId);
                CharacterDatabase.Execute("DELETE FROM mod_warband_homestead_object WHERE id = {}", oldId);
                home.objects.erase(home.objects.begin() + i);
            }
            else ++i;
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
            outMsg = Acore::StringFormat("主房模板 {} 尚未导入数据库。", def->entry);
            return false;
        }

        float z = plot.cz;
        if (map)
        {
            float const gz = map->GetHeight(PHASEMASK_NORMAL, plot.cx, plot.cy, plot.cz + 20.0f, true, MAX_FALL_DISTANCE);
            if (gz > INVALID_HEIGHT && std::fabs(gz - plot.cz) < 30.0f)
                z = gz;
        }
        z += def->zOffset;

        uint64 const newId = InsertHomesteadObjDb(home.accountId, def->entry, plot.cx, plot.cy, z, plot.co, 1.0f, true);
        if (!newId) { outMsg = "写入主建筑失败。"; return false; }

        HomesteadObject obj{ newId, home.accountId, def->entry, plot.cx, plot.cy, z, plot.co, 1.0f, true };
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
            if (map) DespawnHomeGoInMap(map, o.id);
        home.objects.clear();
        home.houseObjId = 0;
        CharacterDatabase.Execute("DELETE FROM mod_warband_homestead_object WHERE account_id = {}", home.accountId);
    }

    bool RemoveMountByIdLocked(Homestead& home, Map* map, uint64 mountId)
    {
        for (size_t i = 0; i < home.mounts.size(); ++i)
        {
            if (home.mounts[i].id == mountId)
            {
                if (map) DespawnMountInMap(map, mountId);
                CharacterDatabase.Execute("DELETE FROM mod_warband_homestead_mount WHERE id = {}", mountId);
                home.mounts.erase(home.mounts.begin() + i);
                return true;
            }
        }
        return false;
    }

    bool ScaleMountByIdLocked(Homestead& home, Map* map, uint64 mountId, float newScale)
    {
        for (HomesteadMount& m : home.mounts)
        {
            if (m.id == mountId)
            {
                m.scale = std::clamp(newScale, 0.4f, 2.5f);
                CharacterDatabase.Execute(
                    "UPDATE mod_warband_homestead_mount SET scale = {:.2f} WHERE id = {}", m.scale, mountId);
                if (map)
                {
                    DespawnMountInMap(map, mountId);
                    ObjectGuid const guid = SpawnHomeCreature(map, NPC_MOUNT_DISPLAY_ENTRY, m.x, m.y, m.z, m.o, m.displayId, m.scale);
                    if (guid)
                    {
                        g_liveMountsByInst[map->GetInstanceId()][mountId] = guid;
                        g_guidToMountMeta[guid] = { mountId, home.accountId };
                    }
                }
                return true;
            }
        }
        return false;
    }
}

namespace WarbandHomestead
{
    bool IsHomesteadEnabled() { return g_homeEnabled.load(); }
    uint32 GetMaxProps() { return g_homeMaxProps.load(); }

    bool IsHouseEntry(uint32 entry)
    {
        for (HouseDef const& h : g_houses)
            if (h.entry == entry)
                return true;
        return false;
    }

    bool IsPlayerInAnyHomestead(Player* player)
    {
        return player && player->GetMapId() == GetHomesteadMapId();
    }

    bool IsPlayerInOwnHomestead(Player* player)
    {
        if (!player || !player->GetSession() || player->GetMapId() != GetHomesteadMapId())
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
        PlotDef plot = FindPlot(home.plotKey);
        return Dist2D(plot.cx, plot.cy, x, y) <= HOMESTEAD_RADIUS;
    }

    bool GetHomesteadObject(uint32 accountId, uint64 propId, WarbandCamp::CampObjectRecord& outRecord)
    {
        if (propId < HOMESTEAD_OBJ_ID_BASE)
            return false;
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        for (auto const& [acc, home] : g_homesteads)
        {
            if (accountId != 0 && acc != accountId) continue;
            for (HomesteadObject const& o : home.objects)
            {
                if (o.id == propId)
                {
                    outRecord.id = o.id;
                    outRecord.accountId = o.accountId;
                    outRecord.spawnGuid = static_cast<uint32>(o.id);
                    outRecord.entry = o.entry;
                    outRecord.map = GetHomesteadMapId();
                    outRecord.x = o.x; outRecord.y = o.y; outRecord.z = o.z;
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
        if (propId < HOMESTEAD_OBJ_ID_BASE) return false;
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        auto it = g_homesteads.find(accountId);
        if (it == g_homesteads.end()) return false;
        for (HomesteadObject const& o : it->second.objects)
            if (o.id == propId) return true;
        return false;
    }

    uint64 FindNearestHomesteadObject(Player* player, float maxDist)
    {
        if (!IsPlayerInOwnHomestead(player)) return 0;
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Map* map = player->GetMap();
        auto lmIt = g_liveByInstance.find(map->GetInstanceId());
        if (lmIt == g_liveByInstance.end()) return 0;
        uint64 bestId = 0;
        float bestDist = maxDist;
        for (auto const& [objId, guid] : lmIt->second)
            if (GameObject* go = map->GetGameObject(guid))
            {
                float const d = player->GetDistance(go);
                if (d < bestDist) { bestDist = d; bestId = objId; }
            }
        return bestId;
    }

    std::vector<uint64> FindNearbyHomesteadObjects(Player* player, float range)
    {
        std::vector<uint64> res;
        if (!IsPlayerInOwnHomestead(player)) return res;
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Map* map = player->GetMap();
        auto lmIt = g_liveByInstance.find(map->GetInstanceId());
        if (lmIt == g_liveByInstance.end()) return res;
        for (auto const& [objId, guid] : lmIt->second)
            if (GameObject* go = map->GetGameObject(guid))
                if (player->GetDistance(go) <= range)
                    res.push_back(objId);
        return res;
    }

    GameObject* GetLiveHomesteadGameObject(Player* player, uint64 propId)
    {
        if (!player || propId < HOMESTEAD_OBJ_ID_BASE || player->GetMapId() != GetHomesteadMapId())
            return nullptr;
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Map* map = player->GetMap();
        auto lmIt = g_liveByInstance.find(map->GetInstanceId());
        if (lmIt == g_liveByInstance.end()) return nullptr;
        auto goIt = lmIt->second.find(propId);
        return (goIt != lmIt->second.end()) ? map->GetGameObject(goIt->second) : nullptr;
    }

    uint64 GetHomesteadObjectIdFromGameObject(GameObject const* go)
    {
        if (!go) return 0;
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        auto it = g_guidToHomeObjId.find(go->GetGUID());
        return (it != g_guidToHomeObjId.end()) ? it->second : 0;
    }

    uint64 PlaceHomesteadObject(Player* player, uint32 entry, float x, float y, float z, float o, float scale, std::string& outError)
    {
        if (!IsPlayerInOwnHomestead(player)) { outError = "请先进入你的个人独立家园（.home go）。"; return 0; }
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        uint32 const accountId = player->GetSession()->GetAccountId();
        Homestead& home = EnsureHomesteadLocked(accountId);
        PlotDef plot = FindPlot(home.plotKey);

        if (Dist2D(plot.cx, plot.cy, x, y) > HOMESTEAD_RADIUS)
            { outError = "目标位置超出了你的独立庄园边界（半径 90 码）。"; return 0; }
        bool const isGM = (player->GetSession()->GetSecurity() >= SEC_GAMEMASTER);
        if (!WarbandCamp::IsEntryAllowedForCamp(entry, isGM, outError))
            return 0;

        uint32 const maxP = GetEffectiveMaxProps(home);
        if (maxP && home.objects.size() >= maxP)
        {
            outError = Acore::StringFormat("家园摆件已达当前等级上限（{} 件），升级领地等级可继续扩容。", maxP);
            return 0;
        }

        scale = (scale <= 0.0f) ? 1.0f : std::clamp(scale, 0.1f, 5.0f);
        bool const isHouse = IsHouseEntry(entry);
        uint64 const id = InsertHomesteadObjDb(accountId, entry, x, y, z, o, scale, isHouse);
        if (!id) { outError = "保存家园物件失败。"; return 0; }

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
        if (!player || propId < HOMESTEAD_OBJ_ID_BASE) { outError = "无效的家园物件。"; return false; }
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        uint32 const accountId = player->GetSession()->GetAccountId();
        bool const isGM = (player->GetSession()->GetSecurity() >= SEC_GAMEMASTER);

        Homestead* owningHome = nullptr;
        HomesteadObject* targetObj = nullptr;
        for (auto& [acc, home] : g_homesteads)
        {
            for (HomesteadObject& obj : home.objects)
                if (obj.id == propId) { owningHome = &home; targetObj = &obj; break; }
            if (targetObj) break;
        }
        if (!targetObj || !owningHome) { outError = "未找到该家园物件。"; return false; }
        if (!isGM && targetObj->accountId != accountId) { outError = "你只能移动自己家园里的物件。"; return false; }

        PlotDef plot = FindPlot(owningHome->plotKey);
        if (Dist2D(plot.cx, plot.cy, x, y) > HOMESTEAD_RADIUS) { outError = "无法将物件移出庄园边界。"; return false; }
        Map* map = player->GetMap();
        if (!map || map->GetId() != GetHomesteadMapId()) { outError = "你当前不在独立家园中。"; return false; }

        targetObj->x = x; targetObj->y = y; targetObj->z = z; targetObj->o = o;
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
        if (!player || scale <= 0.0f || propId < HOMESTEAD_OBJ_ID_BASE) { outError = "无效的缩放参数。"; return false; }
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        uint32 const accountId = player->GetSession()->GetAccountId();
        bool const isGM = (player->GetSession()->GetSecurity() >= SEC_GAMEMASTER);

        HomesteadObject* targetObj = nullptr;
        for (auto& [acc, home] : g_homesteads)
        {
            for (HomesteadObject& obj : home.objects)
                if (obj.id == propId) { targetObj = &obj; break; }
            if (targetObj) break;
        }
        if (!targetObj) { outError = "未找到该家园物件。"; return false; }
        if (!isGM && targetObj->accountId != accountId) { outError = "你只能缩放自己家园里的物件。"; return false; }

        float const clamped = std::clamp(scale, 0.1f, 5.0f);
        targetObj->scale = clamped;
        CharacterDatabase.Execute("UPDATE mod_warband_homestead_object SET scale = {:.2f} WHERE id = {}", clamped, propId);

        Map* map = player->GetMap();
        if (map && map->GetId() == GetHomesteadMapId())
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
        if (!player || propId < HOMESTEAD_OBJ_ID_BASE) { outError = "无效的家园物件。"; return false; }
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        uint32 const accountId = player->GetSession()->GetAccountId();
        bool const isGM = (player->GetSession()->GetSecurity() >= SEC_GAMEMASTER);

        Homestead* owningHome = nullptr;
        size_t idx = 0;
        bool found = false;
        for (auto& [acc, home] : g_homesteads)
        {
            for (size_t i = 0; i < home.objects.size(); ++i)
                if (home.objects[i].id == propId) { owningHome = &home; idx = i; found = true; break; }
            if (found) break;
        }
        if (!found || !owningHome) { outError = "未找到该家园物件。"; return false; }
        if (!isGM && owningHome->objects[idx].accountId != accountId) { outError = "你只能收起自己家园里的物件。"; return false; }

        DespawnHomeGoInMap(player->GetMap(), propId);
        if (owningHome->houseObjId == propId)
        {
            owningHome->houseObjId = 0;
            owningHome->houseKey = "none";
            CharacterDatabase.Execute("UPDATE mod_warband_homestead SET house_key = 'none', house_obj_id = 0 WHERE account_id = {}", owningHome->accountId);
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

    uint32 GetHomesteadMapId() { return g_homeMapId.load(); }

    std::string TrimPlotToken(std::string const& s)
    {
        size_t a = s.find_first_not_of(" \t\r\n");
        if (a == std::string::npos) return "";
        size_t b = s.find_last_not_of(" \t\r\n");
        return s.substr(a, b - a + 1);
    }

    bool ParsePlotFloat(std::string const& s, float& outVal)
    {
        std::string const t = TrimPlotToken(s);
        if (t.empty()) return false;
        char* end = nullptr;
        float const v = std::strtof(t.c_str(), &end);
        if (!end || *end != '\0' || !std::isfinite(v)) return false;
        outVal = v;
        return true;
    }

    void LoadConfig()
    {
        g_homeEnabled = sConfigMgr->GetOption<bool>("WarbandCamp.Homestead.Enabled", true);
        g_homeMaxProps = sConfigMgr->GetOption<uint32>("WarbandCamp.Homestead.MaxProps", HOMESTEAD_DEFAULT_MAX_PROPS);
        g_homeMapId = sConfigMgr->GetOption<uint32>("WarbandCamp.Homestead.MapId", HOMESTEAD_DEFAULT_MAP_ID);

        std::string const rawPlots = TrimPlotToken(sConfigMgr->GetOption<std::string>("WarbandCamp.Homestead.Plots", ""));
        std::vector<PlotDef> parsed;
        if (!rawPlots.empty())
        {
            std::istringstream iss(rawPlots);
            std::string entry;
            while (std::getline(iss, entry, ';'))
            {
                entry = TrimPlotToken(entry);
                if (entry.empty()) continue;
                std::istringstream es(entry);
                std::string tok;
                std::vector<std::string> parts;
                while (std::getline(es, tok, '|'))
                    parts.push_back(TrimPlotToken(tok));
                if (parts.size() < 5 || parts[0].empty() || parts[1].empty()) continue;
                float cx = 0.0f, cy = 0.0f, cz = 0.0f, co = 0.0f;
                if (!ParsePlotFloat(parts[2], cx) || !ParsePlotFloat(parts[3], cy) || !ParsePlotFloat(parts[4], cz))
                    continue;
                if (parts.size() >= 6 && !parts[5].empty() && !ParsePlotFloat(parts[5], co))
                    co = 0.0f;
                parsed.push_back({ ToLowerStr(parts[0]), parts[1], cx, cy, cz, co });
            }
        }
        {
            std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
            g_plots = parsed.empty() ? g_defaultPlots : std::move(parsed);
        }
        LOG_INFO("server", "[warbandcamp] Homestead config loaded: MapId={}, plots={}.",
            g_homeMapId.load(), g_plots.size());
    }
}

// -------------------------------------------------------------------------
// Phase 2 Functional NPCs
// -------------------------------------------------------------------------
class npc_homestead_mount_display : public CreatureScript
{
public:
    npc_homestead_mount_display() : CreatureScript("npc_homestead_mount_display") { }

    bool OnGossipHello(Player* player, Creature* creature) override
    {
        ClearGossipMenuFor(player);
        bool isOwner = false;
        std::string mountName = "珍藏坐骑";
        std::string ownerName = "未知领主";
        {
            std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
            auto it = g_guidToMountMeta.find(creature->GetGUID());
            if (it != g_guidToMountMeta.end())
            {
                uint32 const ownerAcc = it->second.ownerAccount;
                isOwner = (player->GetSession()->GetAccountId() == ownerAcc) || (player->GetSession()->GetSecurity() >= SEC_GAMEMASTER);
                ownerName = GetOwnerName(ownerAcc);
                if (auto hIt = g_homesteads.find(ownerAcc); hIt != g_homesteads.end())
                    for (HomesteadMount const& m : hIt->second.mounts)
                        if (m.id == it->second.mountId) { mountName = m.name; break; }
            }
        }

        AddGossipItemFor(player, GOSSIP_ICON_CHAT,
            Acore::StringFormat("【{}】— 由领主 {} 陈列展示", mountName, ownerName),
            GOSSIP_SENDER_MAIN, 0);
        if (isOwner)
        {
            AddGossipItemFor(player, GOSSIP_ICON_INTERACT_1, "放大展示比例（×1.25）", GOSSIP_SENDER_MAIN, 1);
            AddGossipItemFor(player, GOSSIP_ICON_INTERACT_1, "缩小展示比例（×0.80）", GOSSIP_SENDER_MAIN, 2);
            AddGossipItemFor(player, GOSSIP_ICON_INTERACT_1, "恢复原始大小（1.0）", GOSSIP_SENDER_MAIN, 3);
            AddGossipItemFor(player, GOSSIP_ICON_BATTLE, "收起此展示坐骑", GOSSIP_SENDER_MAIN, 4,
                "确定将这匹坐骑从院子中收起吗？", 0, false);
        }
        SendGossipMenuFor(player, TEXT_MOUNT_DISPLAY, creature->GetGUID());
        return true;
    }

    bool OnGossipSelect(Player* player, Creature* creature, uint32 /*sender*/, uint32 action) override
    {
        CloseGossipMenuFor(player);
        if (action == 0) return true;

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        auto it = g_guidToMountMeta.find(creature->GetGUID());
        if (it == g_guidToMountMeta.end()) return true;
        uint32 const ownerAcc = it->second.ownerAccount;
        if (player->GetSession()->GetAccountId() != ownerAcc && player->GetSession()->GetSecurity() < SEC_GAMEMASTER)
            return true;

        auto hIt = g_homesteads.find(ownerAcc);
        if (hIt == g_homesteads.end()) return true;
        Homestead& home = hIt->second;
        uint64 const mid = it->second.mountId;

        float curScale = 1.0f;
        for (HomesteadMount const& m : home.mounts)
            if (m.id == mid) { curScale = m.scale; break; }

        if (action == 1) ScaleMountByIdLocked(home, player->GetMap(), mid, curScale * 1.25f);
        else if (action == 2) ScaleMountByIdLocked(home, player->GetMap(), mid, curScale * 0.80f);
        else if (action == 3) ScaleMountByIdLocked(home, player->GetMap(), mid, 1.0f);
        else if (action == 4)
        {
            RemoveMountByIdLocked(home, player->GetMap(), mid);
            ChatHandler(player->GetSession()).SendSysMessage("|cff38bdf8[坐骑马厩]|r 已收起该展示坐骑。");
        }
        return true;
    }
};

class npc_homestead_portal_stone : public CreatureScript
{
public:
    npc_homestead_portal_stone() : CreatureScript("npc_homestead_portal_stone") { }

    bool OnGossipHello(Player* player, Creature* creature) override
    {
        ClearGossipMenuFor(player);
        AddGossipItemFor(player, GOSSIP_ICON_TAXI, "传送至：达拉然·克拉苏斯平台", GOSSIP_SENDER_MAIN, 1);
        AddGossipItemFor(player, GOSSIP_ICON_TAXI, "传送至：暴风城（联盟主城）", GOSSIP_SENDER_MAIN, 2);
        AddGossipItemFor(player, GOSSIP_ICON_TAXI, "传送至：奥格瑞玛（部落主城）", GOSSIP_SENDER_MAIN, 3);
        AddGossipItemFor(player, GOSSIP_ICON_TAXI, "传送至：沙塔斯城", GOSSIP_SENDER_MAIN, 4);
        AddGossipItemFor(player, GOSSIP_ICON_BATTLE, "|cffff9900★ 传送至：巨兽岛（80级世界首领岛）|r", GOSSIP_SENDER_MAIN, 5);
        AddGossipItemFor(player, GOSSIP_ICON_INTERACT_1, "返回进入家园前的位置", GOSSIP_SENDER_MAIN, 6);
        SendGossipMenuFor(player, TEXT_PORTAL_STONE, creature->GetGUID());
        return true;
    }

    bool OnGossipSelect(Player* player, Creature* /*creature*/, uint32 /*sender*/, uint32 action) override
    {
        CloseGossipMenuFor(player);
        if (player->IsInCombat())
        {
            ChatHandler(player->GetSession()).SendSysMessage("战斗中无法使用星穹传送法阵。");
            return true;
        }
        switch (action)
        {
            case 1: player->TeleportTo(571, 5814.0f, 448.5f, 658.83f, 3.80f); break;
            case 2: player->TeleportTo(0, -8833.38f, 628.628f, 94.0066f, 1.065f); break;
            case 3: player->TeleportTo(1, 1629.36f, -4373.39f, 31.2564f, 3.548f); break;
            case 4: player->TeleportTo(530, -1838.16f, 5301.79f, -12.428f, 5.95f); break;
            case 5: player->TeleportTo(800, 6006.94f, 1534.93f, 34.58f, 0.0f); break;
            case 6: TeleportPlayerBackFromHome(player); break;
            default: break;
        }
        return true;
    }
};

class npc_homestead_guestbook : public CreatureScript
{
public:
    npc_homestead_guestbook() : CreatureScript("npc_homestead_guestbook") { }

    bool OnGossipHello(Player* player, Creature* creature) override
    {
        ClearGossipMenuFor(player);
        uint32 ownerAcc = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
            ownerAcc = GetHomesteadOwnerOfMapLocked(player->GetMap());
        }
        uint32 const likes = ownerAcc ? GetLikeCount(ownerAcc) : 0;

        AddGossipItemFor(player, GOSSIP_ICON_CHAT,
            Acore::StringFormat("查看最近访客留言（当前获赞 {}）", likes), GOSSIP_SENDER_MAIN, 1);
        AddGossipItemFor(player, GOSSIP_ICON_INTERACT_1, "👍 为这座家园点个赞", GOSSIP_SENDER_MAIN, 2);
        AddGossipItemFor(player, GOSSIP_ICON_VENDOR, "🏆 浏览全服热门家园榜（Top 5）", GOSSIP_SENDER_MAIN, 3);
        SendGossipMenuFor(player, TEXT_GUESTBOOK, creature->GetGUID());
        return true;
    }

    bool OnGossipSelect(Player* player, Creature* creature, uint32 /*sender*/, uint32 action) override
    {
        ChatHandler ch(player->GetSession());
        uint32 ownerAcc = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
            ownerAcc = GetHomesteadOwnerOfMapLocked(player->GetMap());
        }

        if (action == 1)
        {
            CloseGossipMenuFor(player);
            if (!ownerAcc) return true;
            QueryResult r = CharacterDatabase.Query(
                "SELECT author_name, message FROM mod_warband_homestead_guestbook "
                "WHERE owner_account = {} ORDER BY id DESC LIMIT 6", ownerAcc);
            if (!r)
            {
                ch.SendSysMessage("|cff38bdf8[访客簿]|r 暂时还没有留言，使用 |cffffff00.home sign <你想说的话>|r 留下第一条足迹吧！");
                return true;
            }
            ch.SendSysMessage("|cff38bdf8[访客簿]|r 最近访客留言：");
            do
            {
                Field* f = r->Fetch();
                ch.PSendSysMessage("  |cffffe28a{}|r：{}", f[0].Get<std::string>(), f[1].Get<std::string>());
            } while (r->NextRow());
            return true;
        }
        else if (action == 2)
        {
            CloseGossipMenuFor(player);
            if (!ownerAcc) return true;
            uint32 const myAcc = player->GetSession()->GetAccountId();
            CharacterDatabase.Execute(
                "INSERT IGNORE INTO mod_warband_homestead_like (owner_account, liker_account) VALUES ({}, {})",
                ownerAcc, myAcc);
            ch.PSendSysMessage("|cff38bdf8[访客簿]|r 点赞成功！当前家园共收获 |cffffe28a{}|r 个赞！", GetLikeCount(ownerAcc));
            return true;
        }
        else if (action == 3)
        {
            ClearGossipMenuFor(player);
            std::vector<uint32> topAccs;
            QueryResult r = CharacterDatabase.Query(
                "SELECT h.account_id, h.level, COUNT(l.liker_account) AS likes "
                "FROM mod_warband_homestead h "
                "LEFT JOIN mod_warband_homestead_like l ON l.owner_account = h.account_id "
                "WHERE h.privacy = 0 "
                "GROUP BY h.account_id, h.level "
                "ORDER BY likes DESC, h.level DESC LIMIT 5");
            if (r)
            {
                uint32 idx = 0;
                do
                {
                    Field* f = r->Fetch();
                    uint32 const acc = f[0].Get<uint32>();
                    uint8 const lvl = f[1].Get<uint8>();
                    uint32 const lks = static_cast<uint32>(f[2].Get<uint64>());
                    topAccs.push_back(acc);
                    AddGossipItemFor(player, GOSSIP_ICON_TAXI,
                        Acore::StringFormat("#{} {}（Lv.{} · {} 赞）— 点击拜访", idx + 1, GetOwnerName(acc), lvl, lks),
                        GOSSIP_SENDER_MAIN, 100 + idx);
                    ++idx;
                } while (r->NextRow());
            }
            else
            {
                AddGossipItemFor(player, GOSSIP_ICON_CHAT, "暂无公开家园上榜", GOSSIP_SENDER_MAIN, 0);
            }
            {
                std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
                g_guestbookTopCache[player->GetGUID()] = std::move(topAccs);
            }
            SendGossipMenuFor(player, TEXT_GUESTBOOK, creature->GetGUID());
            return true;
        }
        else if (action >= 100 && action < 110)
        {
            CloseGossipMenuFor(player);
            uint32 targetAcc = 0;
            {
                std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
                auto it = g_guestbookTopCache.find(player->GetGUID());
                size_t const idx = action - 100;
                if (it != g_guestbookTopCache.end() && idx < it->second.size())
                    targetAcc = it->second[idx];
            }
            if (targetAcc)
            {
                std::string err;
                if (!TeleportToHomestead(player, targetAcc, err))
                    ch.PSendSysMessage("|cffff5555[独立家园]|r {}", err);
            }
            return true;
        }

        CloseGossipMenuFor(player);
        return true;
    }
};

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
        if (!map || !player || !player->GetSession() || map->GetId() != GetHomesteadMapId())
            return;
        if (player->GetSession()->IsHeadless())
            return;

        uint32 const instId = map->GetInstanceId();
        uint32 const playerAcc = player->GetSession()->GetAccountId();
        uint32 ownerAcc = 0;
        std::string greeting;
        uint8 prevLvl = 1, newLvl = 1;

        {
            std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
            auto it = g_instanceToOwner.find(instId);
            if (it == g_instanceToOwner.end())
            {
                ownerAcc = playerAcc;
                g_instanceToOwner[instId] = ownerAcc;
                g_ownerToInstance[ownerAcc] = instId;
            }
            else
            {
                ownerAcc = it->second;
            }

            Homestead& home = EnsureHomesteadLocked(ownerAcc);
            prevLvl = home.level;
            if (ownerAcc == playerAcc)
            {
                home.lastActive = uint32(time(nullptr));
                CharacterDatabase.Execute(
                    "UPDATE mod_warband_homestead SET last_active = {} WHERE account_id = {}",
                    home.lastActive, ownerAcc);
                SeedStarterHomesteadLocked(home, map);
                auto snap = RefreshHomesteadLevelLocked(home, player);
                newLvl = snap.newLevel;
            }

            MaterialiseHomesteadLocked(home, map);
            greeting = home.greeting;
            g_playerRestFlag[player->GetGUID()] = 1;
        }

        player->m_InstanceValid = true;
        player->SetRestFlag(REST_FLAG_IN_TAVERN);

        if (ownerAcc == playerAcc)
        {
            if (newLvl > prevLvl)
            {
                LevelTier const& t = GetTier(newLvl);
                ChatHandler(player->GetSession()).PSendSysMessage(
                    "|cffffd700[独立家园]|r 恭喜领地晋升至 |cff38bdf8Lv.{} {}|r！（摆件上限 {} 件 / 坐骑展示位 {} 只）",
                    t.level, t.titleZh, t.maxProps, t.maxMounts);
            }
            ChatHandler(player->GetSession()).SendSysMessage(
                "|cff38bdf8[独立家园]|r 欢迎回到你的专属独立位面家园！可打开战团面板「独立位面」切换房型/陈列坐骑/摆放设施，使用 |cffffff00.home exit|r 返回大世界。");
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
                        "|cff38bdf8[独立家园]|r 欢迎拜访 |cffffff00{}|r 的私人家园！可用 |cffffff00.home like|r 点赞、|cffffff00.home exit|r 返回大世界。", ownerName);
            }
        }
    }

    void OnPlayerLeaveAll(Map* map, Player* player) override
    {
        if (!map || !player || map->GetId() != GetHomesteadMapId())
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
            g_guestbookTopCache.erase(player->GetGUID());
        }
        if (removeRest)
            player->RemoveRestFlag(REST_FLAG_IN_TAVERN);
    }

    void OnDestroyInstance(MapInstanced* /*mapInstanced*/, Map* map) override { CleanupMap(map); }
    void OnDestroyMap(Map* map) override { CleanupMap(map); }

private:
    static void CleanupMap(Map* map)
    {
        if (!map || map->GetId() != GetHomesteadMapId()) return;
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        uint32 const instId = map->GetInstanceId();

        if (auto lmIt = g_liveByInstance.find(instId); lmIt != g_liveByInstance.end())
        {
            for (auto const& [objId, guid] : lmIt->second)
                g_guidToHomeObjId.erase(guid);
            g_liveByInstance.erase(lmIt);
        }
        if (auto mmIt = g_liveMountsByInst.find(instId); mmIt != g_liveMountsByInst.end())
        {
            for (auto const& [mid, guid] : mmIt->second)
                g_guidToMountMeta.erase(guid);
            g_liveMountsByInst.erase(mmIt);
        }
        g_liveFacilitiesByInst.erase(instId);

        if (auto ownerIt = g_instanceToOwner.find(instId); ownerIt != g_instanceToOwner.end())
        {
            uint32 const acc = ownerIt->second;
            g_instanceToOwner.erase(ownerIt);
            if (auto backIt = g_ownerToInstance.find(acc); backIt != g_ownerToInstance.end() && backIt->second == instId)
                g_ownerToInstance.erase(backIt);
        }
    }
};

// -------------------------------------------------------------------------
// Startup Table Creation & Self-Healing Migration
// -------------------------------------------------------------------------
class WarbandHomesteadWorldScript : public WorldScript
{
public:
    WarbandHomesteadWorldScript()
        : WorldScript("WarbandHomesteadWorldScript",
            { WORLDHOOK_ON_AFTER_CONFIG_LOAD, WORLDHOOK_ON_STARTUP })
    {
    }

    void OnAfterConfigLoad(bool /*reload*/) override { WarbandHomestead::LoadConfig(); }

    void OnStartup() override
    {
        CharacterDatabase.DirectExecute(
            "CREATE TABLE IF NOT EXISTS mod_warband_homestead ("
            "  account_id INT UNSIGNED NOT NULL,"
            "  plot_key VARCHAR(32) NOT NULL DEFAULT 'verdant',"
            "  house_key VARCHAR(32) NOT NULL DEFAULT 'redridge',"
            "  house_obj_id BIGINT UNSIGNED NOT NULL DEFAULT 0,"
            "  level TINYINT UNSIGNED NOT NULL DEFAULT 1,"
            "  privacy TINYINT UNSIGNED NOT NULL DEFAULT 0,"
            "  greeting VARCHAR(255) NOT NULL DEFAULT '',"
            "  last_active INT UNSIGNED NOT NULL DEFAULT 0,"
            "  created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,"
            "  PRIMARY KEY (account_id)"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci");

        if (!CharacterDatabase.Query("SHOW COLUMNS FROM mod_warband_homestead LIKE 'level'"))
            CharacterDatabase.DirectExecute("ALTER TABLE mod_warband_homestead ADD COLUMN level TINYINT UNSIGNED NOT NULL DEFAULT 1 AFTER house_obj_id");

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

        CharacterDatabase.DirectExecute(
            "CREATE TABLE IF NOT EXISTS mod_warband_homestead_mount ("
            "  id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,"
            "  account_id INT UNSIGNED NOT NULL,"
            "  spell_id INT UNSIGNED NOT NULL,"
            "  display_id INT UNSIGNED NOT NULL,"
            "  mount_name VARCHAR(96) NOT NULL DEFAULT '',"
            "  pos_x FLOAT NOT NULL,"
            "  pos_y FLOAT NOT NULL,"
            "  pos_z FLOAT NOT NULL,"
            "  orientation FLOAT NOT NULL,"
            "  scale FLOAT NOT NULL DEFAULT 1,"
            "  placed_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,"
            "  PRIMARY KEY (id),"
            "  KEY idx_acc (account_id)"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci");

        CharacterDatabase.DirectExecute(
            "CREATE TABLE IF NOT EXISTS mod_warband_homestead_facility ("
            "  account_id INT UNSIGNED NOT NULL,"
            "  facility_key VARCHAR(32) NOT NULL,"
            "  entry INT UNSIGNED NOT NULL,"
            "  pos_x FLOAT NOT NULL,"
            "  pos_y FLOAT NOT NULL,"
            "  pos_z FLOAT NOT NULL,"
            "  orientation FLOAT NOT NULL,"
            "  placed_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,"
            "  PRIMARY KEY (account_id, facility_key)"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci");

        CharacterDatabase.DirectExecute(
            "CREATE TABLE IF NOT EXISTS mod_warband_homestead_guestbook ("
            "  id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,"
            "  owner_account INT UNSIGNED NOT NULL,"
            "  author_account INT UNSIGNED NOT NULL,"
            "  author_name VARCHAR(32) NOT NULL,"
            "  message VARCHAR(200) NOT NULL,"
            "  created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,"
            "  PRIMARY KEY (id),"
            "  KEY idx_owner (owner_account, id)"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci");

        CharacterDatabase.DirectExecute(
            "CREATE TABLE IF NOT EXISTS mod_warband_homestead_like ("
            "  owner_account INT UNSIGNED NOT NULL,"
            "  liker_account INT UNSIGNED NOT NULL,"
            "  liked_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,"
            "  PRIMARY KEY (owner_account, liker_account)"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci");

        LOG_INFO("server", "[warbandcamp] Personal Homestead (Map {}) Phase 1+2 tables verified.", GetHomesteadMapId());
    }
};

// -------------------------------------------------------------------------
// .home Command Suite (Phase 1 + Phase 2)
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

        static ChatCommandTable mountTable =
        {
            { "list",   HandleMountListCommand,   SEC_PLAYER, Console::No },
            { "place",  HandleMountPlaceCommand,  SEC_PLAYER, Console::No },
            { "remove", HandleMountRemoveCommand, SEC_PLAYER, Console::No },
            { "clear",  HandleMountClearCommand,  SEC_PLAYER, Console::No },
        };

        static ChatCommandTable facilityTable =
        {
            { "list",   HandleFacilityListCommand,   SEC_PLAYER, Console::No },
            { "place",  HandleFacilityPlaceCommand,  SEC_PLAYER, Console::No },
            { "remove", HandleFacilityRemoveCommand, SEC_PLAYER, Console::No },
        };

        static ChatCommandTable homeTable =
        {
            { "go",        HandleGoCommand,        SEC_PLAYER, Console::No },
            { "enter",     HandleGoCommand,        SEC_PLAYER, Console::No },
            { "exit",      HandleExitCommand,      SEC_PLAYER, Console::No },
            { "leave",     HandleExitCommand,      SEC_PLAYER, Console::No },
            { "status",    HandleStatusCommand,    SEC_PLAYER, Console::No },
            { "level",     HandleLevelCommand,     SEC_PLAYER, Console::No },
            { "house",     HandleHouseCommand,     SEC_PLAYER, Console::No },
            { "plot",      HandlePlotCommand,      SEC_PLAYER, Console::No },
            { "privacy",   HandlePrivacyCommand,   SEC_PLAYER, Console::No },
            { "greeting",  HandleGreetingCommand,  SEC_PLAYER, Console::No },
            { "visit",     HandleVisitCommand,     SEC_PLAYER, Console::No },
            { "alts",      HandleAltsCommand,      SEC_PLAYER, Console::No },
            { "sign",      HandleSignCommand,      SEC_PLAYER, Console::No },
            { "guestbook", HandleGuestbookCommand, SEC_PLAYER, Console::No },
            { "like",      HandleLikeCommand,      SEC_PLAYER, Console::No },
            { "top",       HandleTopCommand,       SEC_PLAYER, Console::No },
            { "bp",        bpTable },
            { "mount",     mountTable },
            { "facility",  facilityTable },
            { "",          HandleStatusCommand,    SEC_PLAYER, Console::No },
        };

        static ChatCommandTable baseTable = { { "home", homeTable } };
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
        if (!Gate(handler, me)) return true;
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Homestead& home = EnsureHomesteadLocked(me->GetSession()->GetAccountId());
        RefreshHomesteadLevelLocked(home, me);
        DescribeHomestead(handler, home);
        return true;
    }

    static bool HandleLevelCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Homestead& home = EnsureHomesteadLocked(me->GetSession()->GetAccountId());
        auto snap = RefreshHomesteadLevelLocked(home, me);
        LevelTier const& cur = GetTier(home.level);

        handler->PSendSysMessage("|cffffd700[领地等级]|r 当前：|cff38bdf8Lv.{} {}|r（摆件上限 {} 件 / 坐骑展示位 {} 只）",
            cur.level, cur.titleZh, cur.maxProps, cur.maxMounts);
        handler->PSendSysMessage("  战利品进度：家园摆件 |cffffe28a{}|r 件 ｜ 账号坐骑 |cffffe28a{}|r 只 ｜ 账号成就 |cffffe28a{}|r 项",
            snap.props, snap.mounts, snap.achieves);
        if (home.level < 4)
        {
            LevelTier const& nxt = g_levelTiers[home.level];
            handler->PSendSysMessage("  下一级【Lv.{} {}】任意达成一项即可晋升：摆件≥{} / 坐骑≥{} / 成就≥{}（扩容至 {} 件 / {} 坐骑位）",
                nxt.level, nxt.titleZh, nxt.reqProps, nxt.reqMounts, nxt.reqAchieves, nxt.maxProps, nxt.maxMounts);
        }
        else
            handler->SendSysMessage("  恭喜！你的独立家园已达最高传奇等级！");
        return true;
    }

    static bool HandleGoCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        std::string err;
        if (!TeleportToHomestead(me, me->GetSession()->GetAccountId(), err))
            handler->PSendSysMessage("|cffff5555[独立家园]|r {}", err);
        return true;
    }

    static bool HandleExitCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        if (me->IsInCombat()) { handler->SendSysMessage("战斗中无法离开独立家园。"); return true; }
        TeleportPlayerBackFromHome(me);
        return true;
    }

    static bool HandleHouseCommand(ChatHandler* handler, Optional<std::string> keyOpt)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        if (!keyOpt || keyOpt->empty())
        {
            handler->SendSysMessage("可选主房外壳：redridge / twostory / northrend / chapel / druid / orc / tauren / stable / none");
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
        if (!Gate(handler, me)) return true;
        if (!keyOpt || keyOpt->empty())
        {
            handler->PSendSysMessage("可选风景地块：{}", FormatPlotListZh());
            return true;
        }
        std::string const key = ToLowerStr(*keyOpt);
        Optional<PlotDef> newPlot = FindPlotExact(key);
        if (!newPlot) { handler->PSendSysMessage("未找到该地块，可选：{}", FormatPlotListZh()); return true; }

        bool const inOwnHome = IsPlayerInOwnHomestead(me);
        {
            std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
            Homestead& home = EnsureHomesteadLocked(me->GetSession()->GetAccountId());
            if (home.plotKey == newPlot->key)
            {
                handler->PSendSysMessage("|cff38bdf8[独立家园]|r 当前地块已经是【{}】。", newPlot->nameZh);
                return true;
            }
            PlotDef oldPlot = FindPlot(home.plotKey);
            float const dx = newPlot->cx - oldPlot.cx;
            float const dy = newPlot->cy - oldPlot.cy;
            float const dz = newPlot->cz - oldPlot.cz;
            Map* map = inOwnHome ? me->GetMap() : nullptr;

            for (HomesteadObject& obj : home.objects) { if (map) DespawnHomeGoInMap(map, obj.id); obj.x += dx; obj.y += dy; obj.z += dz; }
            for (HomesteadMount& m : home.mounts) { if (map) DespawnMountInMap(map, m.id); m.x += dx; m.y += dy; m.z += dz; }
            for (HomesteadFacility& f : home.facilities) { if (map) DespawnFacilityInMap(map, f.key); f.x += dx; f.y += dy; f.z += dz; }
            home.plotKey = newPlot->key;

            CharacterDatabase.Execute("UPDATE mod_warband_homestead SET plot_key = '{}' WHERE account_id = {}", newPlot->key, home.accountId);
            CharacterDatabase.Execute("UPDATE mod_warband_homestead_object SET pos_x=pos_x+{:.4f}, pos_y=pos_y+{:.4f}, pos_z=pos_z+{:.4f} WHERE account_id={}", dx, dy, dz, home.accountId);
            CharacterDatabase.Execute("UPDATE mod_warband_homestead_mount SET pos_x=pos_x+{:.4f}, pos_y=pos_y+{:.4f}, pos_z=pos_z+{:.4f} WHERE account_id={}", dx, dy, dz, home.accountId);
            CharacterDatabase.Execute("UPDATE mod_warband_homestead_facility SET pos_x=pos_x+{:.4f}, pos_y=pos_y+{:.4f}, pos_z=pos_z+{:.4f} WHERE account_id={}", dx, dy, dz, home.accountId);

            if (map) MaterialiseHomesteadLocked(home, map);
            handler->PSendSysMessage("|cff38bdf8[独立家园]|r 已切换地块至【{}】，建筑、坐骑与设施已整体迁移！", newPlot->nameZh);
            DescribeHomestead(handler, home);
        }
        if (inOwnHome)
            me->NearTeleportTo(newPlot->cx + HOME_SPAWN_OFFSET_X, newPlot->cy, newPlot->cz, newPlot->co);
        return true;
    }

    static bool HandlePrivacyCommand(ChatHandler* handler, Optional<std::string> privOpt)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        if (!privOpt || privOpt->empty()) { handler->SendSysMessage("用法：.home privacy <public|party|guild|private>"); return true; }
        std::string const p = ToLowerStr(*privOpt);
        uint8 val = HOME_PRIV_PUBLIC;
        if (p == "public" || p == "公开") val = HOME_PRIV_PUBLIC;
        else if (p == "party" || p == "小队") val = HOME_PRIV_PARTY;
        else if (p == "guild" || p == "公会") val = HOME_PRIV_GUILD;
        else if (p == "private" || p == "私有") val = HOME_PRIV_PRIVATE;
        else { handler->SendSysMessage("无效权限，可选：public / party / guild / private"); return true; }

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Homestead& home = EnsureHomesteadLocked(me->GetSession()->GetAccountId());
        home.privacy = val;
        CharacterDatabase.Execute("UPDATE mod_warband_homestead SET privacy = {} WHERE account_id = {}", val, home.accountId);
        handler->PSendSysMessage("|cff38bdf8[独立家园]|r 访问权限已更新为：【{}】。", PrivacyNameZh(val));
        DescribeHomestead(handler, home);
        return true;
    }

    static bool HandleGreetingCommand(ChatHandler* handler, Tail text)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        std::string msg = std::string(text);
        if (msg.size() > 200) msg = msg.substr(0, 200);
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Homestead& home = EnsureHomesteadLocked(me->GetSession()->GetAccountId());
        home.greeting = msg;
        CharacterDatabase.Execute("UPDATE mod_warband_homestead SET greeting = '{}' WHERE account_id = {}", EscapeSql(msg), home.accountId);
        handler->SendSysMessage(msg.empty() ? "|cff38bdf8[独立家园]|r 已清空访客欢迎语。" : "|cff38bdf8[独立家园]|r 访客欢迎语已更新。");
        return true;
    }

    static bool HandleVisitCommand(ChatHandler* handler, Optional<std::string> targetOpt)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        if (!targetOpt || targetOpt->empty()) { handler->SendSysMessage("用法：.home visit <好友角色名>"); return true; }
        std::string const targetName = *targetOpt;
        uint32 targetAcc = 0;
        if (Player* online = ObjectAccessor::FindPlayerByName(targetName, true))
        {
            if (online->GetSession()) targetAcc = online->GetSession()->GetAccountId();
        }
        else if (QueryResult r = CharacterDatabase.Query("SELECT account FROM characters WHERE name = '{}' LIMIT 1", EscapeSql(targetName)))
            targetAcc = r->Fetch()[0].Get<uint32>();
        if (!targetAcc) { handler->PSendSysMessage("|cffff5555[独立家园]|r 未找到角色「{}」。", targetName); return true; }
        std::string err;
        if (!TeleportToHomestead(me, targetAcc, err))
            handler->PSendSysMessage("|cffff5555[独立家园]|r {}", err);
        return true;
    }

    static bool HandleAltsCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
#if !defined(MOD_PLAYERBOTS)
        handler->SendSysMessage("召回小号功能需要启用 mod-playerbots。");
        return true;
#else
        if (!IsPlayerInOwnHomestead(me)) { handler->SendSysMessage("请先进入你的个人独立家园（.home go）。"); return true; }
        uint32 const accountId = me->GetSession()->GetAccountId();
        TeamId const ownerTeam = me->GetTeamId();
        PlotDef plot = g_defaultPlots[0];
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
                if (Player::TeamIdForRace(f[1].Get<uint8>()) != ownerTeam) continue;
                std::string const name = f[0].Get<std::string>();
                if (!ObjectAccessor::FindPlayerByName(name, true))
                    ChatHandler(me->GetSession()).ParseCommands(".playerbots bot add " + name);
                if (Player* alt = ObjectAccessor::FindPlayerByName(name, true))
                {
                    float const angle = (2.0f * float(M_PI) * float(slot)) / float(HOME_MAX_ALTS);
                    float const ax = plot.cx + HOME_SPAWN_OFFSET_X + std::cos(angle) * HOME_ALT_RING;
                    float const ay = plot.cy + std::sin(angle) * HOME_ALT_RING;
                    alt->SetForcedInstanceId(GetHomesteadMapId(), me->GetMap()->GetInstanceId());
                    alt->TeleportTo(GetHomesteadMapId(), ax, ay, plot.cz, std::atan2(plot.cy - ay, plot.cx - ax));
                    if (PlayerbotAI* botAI = sPlayerbotsMgr.GetPlayerbotAI(alt))
                        botAI->ChangeStrategy("-follow", BOT_STATE_NON_COMBAT);
                    ++slot; ++woken;
                }
                if (slot >= HOME_MAX_ALTS) break;
            } while (r->NextRow());
        }
        handler->PSendSysMessage("|cff38bdf8[独立家园]|r 已尝试唤回 {} 名账号小号。", woken);
        return true;
#endif
    }

    // ---- Phase 2: Starlight Mount Stable ----
    static bool HandleMountListCommand(ChatHandler* handler, Tail rawFilter)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        std::string const filter = ToLowerStr(TrimStr(std::string(rawFilter)));
        uint32 const acc = me->GetSession()->GetAccountId();
        auto mounts = CollectAccountMounts(me, acc);

        uint32 curPlaced = 0, maxPlaced = 3;
        {
            std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
            Homestead& home = EnsureHomesteadLocked(acc);
            RefreshHomesteadLevelLocked(home, me);
            curPlaced = static_cast<uint32>(home.mounts.size());
            maxPlaced = GetTier(home.level).maxMounts;
        }

        handler->PSendSysMessage("|cff38bdf8[坐骑马厩]|r 账号共收藏 |cffffe28a{}|r 只坐骑（院内已展示 {} / {} 只）：", mounts.size(), curPlaced, maxPlaced);
        uint32 shown = 0;
        for (LearnedMountInfo const& m : mounts)
        {
            if (!filter.empty() && ToLowerStr(m.name).find(filter) == std::string::npos && std::to_string(m.spellId).find(filter) == std::string::npos)
                continue;
            handler->PSendSysMessage("  [{}] |cffffe28a{}|r — 输入 .home mount place {} 放出", m.spellId, m.name, m.spellId);
            if (++shown >= 20) break;
        }
        if (shown == 0)
            handler->SendSysMessage("  未匹配到符合关键词的已学坐骑。");
        return true;
    }

    static bool HandleMountPlaceCommand(ChatHandler* handler, Tail rawArg)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        if (!IsPlayerInOwnHomestead(me))
        {
            handler->SendSysMessage("请先进入你的个人独立家园（.home go）再放出展示坐骑。");
            return true;
        }
        std::string const arg = TrimStr(std::string(rawArg));
        if (arg.empty())
        {
            handler->SendSysMessage("用法：.home mount place <坐骑法术ID 或 中文名关键词>");
            return true;
        }

        uint32 const acc = me->GetSession()->GetAccountId();
        auto mounts = CollectAccountMounts(me, acc);
        LearnedMountInfo const* pick = nullptr;
        uint32 asId = 0;
        try { asId = static_cast<uint32>(std::stoul(arg)); } catch (...) { asId = 0; }
        std::string const lowArg = ToLowerStr(arg);
        for (LearnedMountInfo const& m : mounts)
        {
            if (asId && m.spellId == asId) { pick = &m; break; }
            if (!asId && ToLowerStr(m.name).find(lowArg) != std::string::npos) { pick = &m; break; }
        }
        if (!pick)
        {
            handler->PSendSysMessage("|cffff5555[坐骑马厩]|r 未在你的账号收藏中找到匹配「{}」的坐骑（可先 .home mount list 查询）。", arg);
            return true;
        }

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Homestead& home = EnsureHomesteadLocked(acc);
        RefreshHomesteadLevelLocked(home, me);
        uint32 const cap = GetTier(home.level).maxMounts;
        if (home.mounts.size() >= cap)
        {
            handler->PSendSysMessage("|cffff5555[坐骑马厩]|r 展示位已满（{} / {} 只），升级领地等级可解锁更多展示位！", home.mounts.size(), cap);
            return true;
        }
        PlotDef plot = FindPlot(home.plotKey);
        if (Dist2D(plot.cx, plot.cy, me->GetPositionX(), me->GetPositionY()) > HOMESTEAD_RADIUS)
        {
            handler->SendSysMessage("请站在你的 90 码庄园范围内放出坐骑。");
            return true;
        }

        float const x = me->GetPositionX(), y = me->GetPositionY(), z = me->GetPositionZ(), o = me->GetOrientation();
        CharacterDatabase.DirectExecute(
            "INSERT INTO mod_warband_homestead_mount (account_id, spell_id, display_id, mount_name, pos_x, pos_y, pos_z, orientation, scale) "
            "VALUES ({}, {}, {}, '{}', {:.4f}, {:.4f}, {:.4f}, {:.4f}, 1.0)",
            acc, pick->spellId, pick->displayId, EscapeSql(pick->name), x, y, z, o);
        uint64 mid = 0;
        if (QueryResult r = CharacterDatabase.Query("SELECT id FROM mod_warband_homestead_mount WHERE account_id = {} ORDER BY id DESC LIMIT 1", acc))
            mid = r->Fetch()[0].Get<uint64>();
        if (!mid) { handler->SendSysMessage("保存展示坐骑失败。"); return true; }

        home.mounts.push_back({ mid, acc, pick->spellId, pick->displayId, pick->name, x, y, z, o, 1.0f });
        ObjectGuid const guid = SpawnHomeCreature(me->GetMap(), NPC_MOUNT_DISPLAY_ENTRY, x, y, z, o, pick->displayId, 1.0f);
        if (guid)
        {
            g_liveMountsByInst[me->GetMap()->GetInstanceId()][mid] = guid;
            g_guidToMountMeta[guid] = { mid, acc };
        }
        handler->PSendSysMessage("|cff38bdf8[坐骑马厩]|r 已在脚下陈列珍藏坐骑【{}】（{} / {} 只）！点击坐骑可调整大小或收起。",
            pick->name, home.mounts.size(), cap);
        DescribeHomestead(handler, home);
        return true;
    }

    static bool HandleMountRemoveCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        if (!IsPlayerInOwnHomestead(me)) { handler->SendSysMessage("请先进入你的个人独立家园。"); return true; }
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Homestead& home = EnsureHomesteadLocked(me->GetSession()->GetAccountId());
        uint64 bestId = 0;
        float bestDist = 25.0f;
        std::string bestName;
        for (HomesteadMount const& m : home.mounts)
        {
            float const d = Dist2D(me->GetPositionX(), me->GetPositionY(), m.x, m.y);
            if (d < bestDist) { bestDist = d; bestId = m.id; bestName = m.name; }
        }
        if (!bestId) { handler->SendSysMessage("附近 25 码内没有可收起的展示坐骑。"); return true; }
        RemoveMountByIdLocked(home, me->GetMap(), bestId);
        handler->PSendSysMessage("|cff38bdf8[坐骑马厩]|r 已收起【{}】。", bestName);
        DescribeHomestead(handler, home);
        return true;
    }

    static bool HandleMountClearCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Homestead& home = EnsureHomesteadLocked(me->GetSession()->GetAccountId());
        Map* map = IsPlayerInOwnHomestead(me) ? me->GetMap() : nullptr;
        for (HomesteadMount const& m : home.mounts)
            if (map) DespawnMountInMap(map, m.id);
        home.mounts.clear();
        CharacterDatabase.Execute("DELETE FROM mod_warband_homestead_mount WHERE account_id = {}", home.accountId);
        handler->SendSysMessage("|cff38bdf8[坐骑马厩]|r 已清空全部院内展示坐骑。");
        DescribeHomestead(handler, home);
        return true;
    }

    // ---- Phase 2: Functional Facilities ----
    static bool HandleFacilityListCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Homestead& home = EnsureHomesteadLocked(me->GetSession()->GetAccountId());
        RefreshHomesteadLevelLocked(home, me);
        handler->PSendSysMessage("|cff38bdf8[领地设施]|r 当前等级 Lv.{}（已解锁以下设施，输入 .home facility place <代码> 摆到脚下）：", home.level);
        for (FacilityDef const& f : g_facilities)
        {
            bool placed = false;
            for (HomesteadFacility const& hf : home.facilities)
                if (hf.key == f.key) { placed = true; break; }
            handler->PSendSysMessage("  [{}] {}（Lv.{}解锁）— {}",
                f.key, f.nameZh, f.minLevel,
                home.level < f.minLevel ? "|cff94a3b8未解锁|r" : (placed ? "|cff6ee7b7已摆放|r" : "|cffffe28a可摆放|r"));
        }
        return true;
    }

    static bool HandleFacilityPlaceCommand(ChatHandler* handler, Optional<std::string> keyOpt)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        if (!IsPlayerInOwnHomestead(me)) { handler->SendSysMessage("请先进入你的个人独立家园（.home go）。"); return true; }
        if (!keyOpt || keyOpt->empty()) { return HandleFacilityListCommand(handler); }
        FacilityDef const* def = FindFacility(ToLowerStr(*keyOpt));
        if (!def) { handler->SendSysMessage("未找到该设施代码，请先 .home facility list 查看。"); return true; }

        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Homestead& home = EnsureHomesteadLocked(me->GetSession()->GetAccountId());
        RefreshHomesteadLevelLocked(home, me);
        if (home.level < def->minLevel)
        {
            handler->PSendSysMessage("|cffff5555[领地设施]|r 【{}】需要领地达到 Lv.{} 才能解锁（.home level 查看进度）。", def->nameZh, def->minLevel);
            return true;
        }
        UpsertFacilityLocked(home, me->GetMap(), *def, me->GetPositionX(), me->GetPositionY(), me->GetPositionZ(), me->GetOrientation());
        handler->PSendSysMessage("|cff38bdf8[领地设施]|r 已将【{}】安置在你脚下！", def->nameZh);
        return true;
    }

    static bool HandleFacilityRemoveCommand(ChatHandler* handler, Optional<std::string> keyOpt)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        if (!keyOpt || keyOpt->empty()) { handler->SendSysMessage("用法：.home facility remove <设施代码>"); return true; }
        std::string const key = ToLowerStr(*keyOpt);
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        Homestead& home = EnsureHomesteadLocked(me->GetSession()->GetAccountId());
        Map* map = IsPlayerInOwnHomestead(me) ? me->GetMap() : nullptr;
        for (size_t i = 0; i < home.facilities.size(); ++i)
        {
            if (home.facilities[i].key == key)
            {
                if (map) DespawnFacilityInMap(map, key);
                CharacterDatabase.Execute("DELETE FROM mod_warband_homestead_facility WHERE account_id = {} AND facility_key = '{}'", home.accountId, key);
                home.facilities.erase(home.facilities.begin() + i);
                handler->PSendSysMessage("|cff38bdf8[领地设施]|r 已收起设施 [{}]。", key);
                return true;
            }
        }
        handler->SendSysMessage("当前未摆放该设施。");
        return true;
    }

    // ---- Phase 2: Guestbook, Likes & Top 5 Ranking ----
    static bool HandleSignCommand(ChatHandler* handler, Tail rawMsg)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        std::string msg = TrimStr(std::string(rawMsg));
        if (msg.empty()) { handler->SendSysMessage("用法：.home sign <留言内容>"); return true; }
        if (msg.size() > 180) msg = msg.substr(0, 180);

        uint32 ownerAcc = me->GetSession()->GetAccountId();
        if (me->GetMapId() == GetHomesteadMapId())
        {
            std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
            if (uint32 curOwner = GetHomesteadOwnerOfMapLocked(me->GetMap()))
                ownerAcc = curOwner;
        }
        CharacterDatabase.Execute(
            "INSERT INTO mod_warband_homestead_guestbook (owner_account, author_account, author_name, message) "
            "VALUES ({}, {}, '{}', '{}')",
            ownerAcc, me->GetSession()->GetAccountId(), EscapeSql(me->GetName()), EscapeSql(msg));
        handler->SendSysMessage("|cff38bdf8[访客簿]|r 留言已刻上石碑！");
        return true;
    }

    static bool HandleGuestbookCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        uint32 ownerAcc = me->GetSession()->GetAccountId();
        if (me->GetMapId() == GetHomesteadMapId())
        {
            std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
            if (uint32 curOwner = GetHomesteadOwnerOfMapLocked(me->GetMap()))
                ownerAcc = curOwner;
        }
        QueryResult r = CharacterDatabase.Query(
            "SELECT author_name, message FROM mod_warband_homestead_guestbook WHERE owner_account = {} ORDER BY id DESC LIMIT 8", ownerAcc);
        if (!r) { handler->SendSysMessage("|cff38bdf8[访客簿]|r 暂无留言。"); return true; }
        handler->PSendSysMessage("|cff38bdf8[访客簿]|r {} 的家园最近留言：", GetOwnerName(ownerAcc));
        do
        {
            Field* f = r->Fetch();
            handler->PSendSysMessage("  |cffffe28a{}|r：{}", f[0].Get<std::string>(), f[1].Get<std::string>());
        } while (r->NextRow());
        return true;
    }

    static bool HandleLikeCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        uint32 ownerAcc = me->GetSession()->GetAccountId();
        if (me->GetMapId() == GetHomesteadMapId())
        {
            std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
            if (uint32 curOwner = GetHomesteadOwnerOfMapLocked(me->GetMap()))
                ownerAcc = curOwner;
        }
        CharacterDatabase.Execute(
            "INSERT IGNORE INTO mod_warband_homestead_like (owner_account, liker_account) VALUES ({}, {})",
            ownerAcc, me->GetSession()->GetAccountId());
        handler->PSendSysMessage("|cff38bdf8[访客簿]|r 点赞成功！当前家园获赞：|cffffe28a{}|r", GetLikeCount(ownerAcc));
        return true;
    }

    static bool HandleTopCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        QueryResult r = CharacterDatabase.Query(
            "SELECT h.account_id, h.level, COUNT(l.liker_account) AS likes "
            "FROM mod_warband_homestead h "
            "LEFT JOIN mod_warband_homestead_like l ON l.owner_account = h.account_id "
            "WHERE h.privacy = 0 "
            "GROUP BY h.account_id, h.level "
            "ORDER BY likes DESC, h.level DESC LIMIT 5");
        if (!r) { handler->SendSysMessage("|cff38bdf8[热门家园榜]|r 暂无公开家园上榜。"); return true; }
        handler->SendSysMessage("|cffffd700[全服热门家园榜 Top 5]|r（输入 .home visit <领主名> 一键串门）：");
        uint32 idx = 1;
        do
        {
            Field* f = r->Fetch();
            uint32 const acc = f[0].Get<uint32>();
            handler->PSendSysMessage("  #{} |cffffe28a{}|r — Lv.{} ｜ {} 赞", idx++, GetOwnerName(acc), f[1].Get<uint8>(), f[2].Get<uint64>());
        } while (r->NextRow());
        return true;
    }

    // ---- Phase 1: Blueprints ----
    static bool HandleBpListCommand(ChatHandler* handler)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        uint32 const acc = me->GetSession()->GetAccountId();
        QueryResult r = CharacterDatabase.Query(
            "SELECT name FROM mod_warband_homestead_blueprint WHERE account_id = {} ORDER BY updated_at DESC", acc);
        if (!r) { handler->SendSysMessage("|cff38bdf8[家园蓝图]|r 你还没有保存任何装修蓝图。"); return true; }
        std::string names;
        uint32 count = 0;
        do { if (count > 0) names += "、"; names += r->Fetch()[0].Get<std::string>(); ++count; } while (r->NextRow());
        handler->PSendSysMessage("|cff38bdf8[家园蓝图]|r 已保存 {} / {} 套：{}", count, HOMESTEAD_MAX_BLUEPRINTS, names);
        return true;
    }

    static bool HandleBpSaveCommand(ChatHandler* handler, Tail rawName)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        std::string const name = TrimStr(std::string(rawName));
        if (name.empty() || name.size() > 48) { handler->SendSysMessage("请输入有效的蓝图名称（1~48 字节）。"); return true; }
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        uint32 const acc = me->GetSession()->GetAccountId();
        Homestead& home = EnsureHomesteadLocked(acc);
        std::string const escName = EscapeSql(name);
        bool const exists = CharacterDatabase.Query(
            "SELECT 1 FROM mod_warband_homestead_blueprint WHERE account_id = {} AND name = '{}' LIMIT 1", acc, escName) != nullptr;
        if (!exists && GetBlueprintCount(acc) >= HOMESTEAD_MAX_BLUEPRINTS)
        {
            handler->PSendSysMessage("|cffff5555[家园蓝图]|r 蓝图已达上限（{} 套）。", HOMESTEAD_MAX_BLUEPRINTS);
            return true;
        }
        std::string const payload = BuildBlueprintPayloadLocked(home);
        CharacterDatabase.Execute(
            "REPLACE INTO mod_warband_homestead_blueprint (account_id, name, plot_key, house_key, payload) VALUES ({}, '{}', '{}', '{}', '{}')",
            acc, escName, home.plotKey, home.houseKey, EscapeSql(payload));
        handler->PSendSysMessage("|cff38bdf8[家园蓝图]|r 已保存蓝图「{}」（共 {} 件建筑与家具）。", name, home.objects.size());
        return true;
    }

    static bool HandleBpLoadCommand(ChatHandler* handler, Tail rawName)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        std::string const name = TrimStr(std::string(rawName));
        if (name.empty()) { handler->SendSysMessage("用法：.home bp load <蓝图名称>"); return true; }
        std::lock_guard<std::recursive_mutex> lock(g_homeMutex);
        uint32 const acc = me->GetSession()->GetAccountId();
        QueryResult r = CharacterDatabase.Query(
            "SELECT house_key, payload FROM mod_warband_homestead_blueprint WHERE account_id = {} AND name = '{}' LIMIT 1", acc, EscapeSql(name));
        if (!r) { handler->PSendSysMessage("|cffff5555[家园蓝图]|r 未找到蓝图「{}」。", name); return true; }

        Field* f = r->Fetch();
        std::string const bpHouse = f[0].Get<std::string>();
        std::string const payload = f[1].Get<std::string>();
        Homestead& home = EnsureHomesteadLocked(acc);
        Map* map = IsPlayerInOwnHomestead(me) ? me->GetMap() : nullptr;
        PlotDef plot = FindPlot(home.plotKey);

        ClearAllHomeObjectsLocked(home, map);
        uint32 restored = 0;
        std::istringstream iss(payload);
        std::string item;
        uint32 const maxP = GetEffectiveMaxProps(home);
        while (std::getline(iss, item, ';'))
        {
            if (item.empty() || (maxP && restored >= maxP)) continue;
            uint32 entry = 0, isHouseInt = 0;
            float dx = 0.0f, dy = 0.0f, dz = 0.0f, o = 0.0f, sc = 1.0f;
            if (sscanf(item.c_str(), "%u,%f,%f,%f,%f,%f,%u", &entry, &dx, &dy, &dz, &o, &sc, &isHouseInt) != 7) continue;
            if (!sObjectMgr->GetGameObjectTemplate(entry)) continue;
            bool const isHouse = (isHouseInt != 0);
            float const x = plot.cx + dx, y = plot.cy + dy, z = plot.cz + dz;
            if (uint64 nid = InsertHomesteadObjDb(acc, entry, x, y, z, o, std::clamp(sc, 0.1f, 5.0f), isHouse))
            {
                home.objects.push_back({ nid, acc, entry, x, y, z, o, std::clamp(sc, 0.1f, 5.0f), isHouse });
                if (isHouse && home.houseObjId == 0) home.houseObjId = nid;
                ++restored;
            }
        }
        home.houseKey = bpHouse;
        CharacterDatabase.Execute("UPDATE mod_warband_homestead SET house_key = '{}', house_obj_id = {} WHERE account_id = {}", EscapeSql(bpHouse), home.houseObjId, acc);
        if (map) MaterialiseHomesteadLocked(home, map);
        handler->PSendSysMessage("|cff38bdf8[家园蓝图]|r 已还原蓝图「{}」，共恢复 {} 件建筑与家具！", name, restored);
        DescribeHomestead(handler, home);
        return true;
    }

    static bool HandleBpDelCommand(ChatHandler* handler, Tail rawName)
    {
        Player* me = nullptr;
        if (!Gate(handler, me)) return true;
        std::string const name = TrimStr(std::string(rawName));
        if (name.empty()) { handler->SendSysMessage("用法：.home bp del <蓝图名称>"); return true; }
        CharacterDatabase.Execute("DELETE FROM mod_warband_homestead_blueprint WHERE account_id = {} AND name = '{}'", me->GetSession()->GetAccountId(), EscapeSql(name));
        handler->PSendSysMessage("|cff38bdf8[家园蓝图]|r 已删除蓝图「{}」。", name);
        return true;
    }
};

void AddWarbandHomesteadScripts()
{
    new WarbandHomesteadMapScript();
    new WarbandHomesteadWorldScript();
    new WarbandHomesteadCommand();
    new npc_homestead_mount_display();
    new npc_homestead_portal_stone();
    new npc_homestead_guestbook();
}
