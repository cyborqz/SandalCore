// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  sportfish/data.cpp: see sportfish/data.h.
//
//  Where each number lives in content.db:
//    lures        `item` rows whose item_equip_slot is slot 74 (FishingLure) and whose name starts "Consumable_Fishing_Sport_Lure"; their stat block (`stat_block_stat`) holds the
//                 Artisan_Gathering_Fishing_Sport_* stats (the `record` table names each stat)
//    chum         `item_use.cast_ability_guid` = Economy_SportFishingChum
//    species      the `record` of the spawn table named Sport_Fishing_Spawn_Table_Freshwater_01 (SportFishSpawnDistribution: blueprint and StatId)
//    ranges       the `record` named FishingSizeData_<Species>_<Fry|Medium|Large> (SizeDetails)
//    sizes        the `record`s SportFish_Small / _Medium / _Large (StatInitializerListRecordBase: Health and its regeneration) and the three HookXp reward tables
//    the ground   `npc_set` named Sport_Fishing_Fresh_Water_Riverlands and its first member, with the instance's respawn time
// ============================================================================
#include "sportfish/data.h"

#include <nlohmann/json.hpp>
#include <sqlite3.h>
#include <zlib.h>

#include <cstdlib>
#include <memory>

namespace aoc::worldd::sportfish {

namespace {

// The fish Blueprint's size settings name these records (read from the fish Blueprint, which content.db does not hold): the stat list of each size and its hook reward table.
constexpr int64_t kSizeStatList[kSizes] = {6064634501181931520ll, 6064634501182455809ll, 6064634501182849026ll};
constexpr int64_t kHookXpTable[kSizes] = {6064634618853720064ll, 6064634618859028481ll, 6064634618859356162ll};
constexpr int64_t kStatHealth = 108986352686712ll;               // Health
constexpr int64_t kStatHealthRegeneration = 109343399171806ll;   // HealthRegeneration
constexpr const char* kSpawnTable = "Sport_Fishing_Spawn_Table_Freshwater_01";
constexpr const char* kGroundSet = "Sport_Fishing_Fresh_Water_Riverlands";

struct Db {
    sqlite3* db = nullptr;
    ~Db() {
        if (db) sqlite3_close(db);
    }
};

struct Stmt {
    sqlite3_stmt* s = nullptr;
    Stmt(sqlite3* db, const char* sql) {
        if (sqlite3_prepare_v2(db, sql, -1, &s, nullptr) != SQLITE_OK) s = nullptr;
    }
    ~Stmt() {
        if (s) sqlite3_finalize(s);
    }
    bool ok() const { return s != nullptr; }
};

std::string text_of(sqlite3_stmt* s, int col) {
    const unsigned char* t = sqlite3_column_text(s, col);
    return t ? reinterpret_cast<const char*>(t) : std::string();
}

/// The gzip-inflated JSON of a `record` row (capped at 1 MB); a discarded value for a row that is missing or does not read.
nlohmann::json record_json(sqlite3* db, const char* where_sql, const std::string& key_text, int64_t key_int, bool by_name) {
    Stmt q(db, where_sql);
    if (!q.ok()) return nlohmann::json(nlohmann::json::value_t::discarded);
    if (by_name) sqlite3_bind_text(q.s, 1, key_text.c_str(), -1, SQLITE_TRANSIENT);
    else sqlite3_bind_int64(q.s, 1, key_int);
    if (sqlite3_step(q.s) != SQLITE_ROW) return nlohmann::json(nlohmann::json::value_t::discarded);
    const void* blob = sqlite3_column_blob(q.s, 0);
    const int n = sqlite3_column_bytes(q.s, 0);
    if (!blob || n <= 0) return nlohmann::json(nlohmann::json::value_t::discarded);
    const auto* bytes = static_cast<const uint8_t*>(blob);
    std::string payload;
    constexpr size_t kMax = 1024 * 1024;
    if (n >= 2 && bytes[0] == 0x1fu && bytes[1] == 0x8bu) {
        z_stream zs{};
        zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(bytes));
        zs.avail_in = static_cast<uInt>(n);
        if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) return nlohmann::json(nlohmann::json::value_t::discarded);
        uint8_t chunk[16384];
        int rc = Z_OK;
        while (rc == Z_OK) {
            zs.next_out = chunk;
            zs.avail_out = static_cast<uInt>(sizeof(chunk));
            rc = inflate(&zs, Z_NO_FLUSH);
            const size_t produced = sizeof(chunk) - zs.avail_out;
            if (payload.size() + produced > kMax) {
                inflateEnd(&zs);
                return nlohmann::json(nlohmann::json::value_t::discarded);
            }
            if (produced > 0) payload.append(reinterpret_cast<const char*>(chunk), produced);
            if (rc == Z_OK && zs.avail_in == 0 && produced == 0) break;
        }
        inflateEnd(&zs);
        if (rc != Z_STREAM_END) return nlohmann::json(nlohmann::json::value_t::discarded);
    } else {
        payload.assign(reinterpret_cast<const char*>(bytes), static_cast<size_t>(n));
    }
    return nlohmann::json::parse(payload, nullptr, false);
}

constexpr const char* kByName = "SELECT data FROM record WHERE name = ?1 LIMIT 1";
constexpr const char* kByGuid = "SELECT data FROM record WHERE guid = ?1 LIMIT 1";

double number_of(const nlohmann::json& j) {
    if (j.is_number()) return j.get<double>();
    if (j.is_string()) return std::atof(j.get<std::string>().c_str());
    return 0;
}

}  // namespace

std::string Species::archetype() const {
    const size_t dot = blueprint.rfind('.');
    const std::string package = dot == std::string::npos ? blueprint : blueprint.substr(0, dot);
    const size_t slash = package.rfind('/');
    const std::string leaf_name = slash == std::string::npos ? package : package.substr(slash + 1);
    return package + ".Default__" + leaf_name + "_C";
}

const Lure* Data::lure(int64_t item) const {
    for (const Lure& l : lures) {
        if (l.item == item) return &l;
    }
    return nullptr;
}

bool Data::is_chum(int64_t item) const {
    for (const int64_t c : chum_items) {
        if (c == item) return true;
    }
    return false;
}

std::optional<Data> Data::load(const std::string& content_db_path, std::string& error) {
    error.clear();
    Db handle;
    if (sqlite3_open_v2(content_db_path.c_str(), &handle.db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        error = "content.db does not open: " + content_db_path;
        return std::nullopt;
    }
    sqlite3* db = handle.db;
    Data out;
    out.path = content_db_path;

    // the stats by name
    std::map<std::string, int64_t> stat_guid;
    {
        Stmt q(db, "SELECT guid, name FROM record WHERE name LIKE 'Artisan_Gathering_Fishing_Sport_%'");
        if (!q.ok()) {
            error = "content.db has no record table";
            return std::nullopt;
        }
        while (sqlite3_step(q.s) == SQLITE_ROW) stat_guid[text_of(q.s, 1)] = sqlite3_column_int64(q.s, 0);
    }
    const auto stat = [&](const char* suffix) -> int64_t {
        const auto it = stat_guid.find(std::string("Artisan_Gathering_Fishing_Sport_") + suffix);
        return it == stat_guid.end() ? 0 : it->second;
    };
    const int64_t s_rate = stat("Hook_Rate"), s_power = stat("Power");
    const int64_t s_size[kSizes] = {stat("Size_Small"), stat("Size_Medium"), stat("Size_Large")};
    if (!s_rate || !s_size[0] || !s_size[1] || !s_size[2]) {
        error = "content.db names no Sport_Hook_Rate or Sport_Size_* stat";
        return std::nullopt;
    }

    // the species: the spawn table's blueprints and the stat of each
    {
        const nlohmann::json j = record_json(db, kByName, kSpawnTable, 0, true);
        if (j.is_discarded() || !j.contains("SportFishSpawnDistribution")) {
            error = std::string("content.db has no spawn table ") + kSpawnTable;
            return std::nullopt;
        }
        for (const auto& e : j["SportFishSpawnDistribution"]) {
            Species s;
            s.blueprint = e.value("SportFishBlueprint", std::string());
            s.stat = e.contains("StatId") ? e["StatId"].value("Guid", int64_t(0)) : 0;
            const size_t us = s.blueprint.find("SportFish_");
            const size_t end = s.blueprint.find('.', us == std::string::npos ? 0 : us);
            if (us != std::string::npos && end != std::string::npos) s.leaf = s.blueprint.substr(us + 10, end - us - 10);
            if (s.leaf.empty() || !s.stat) {
                error = "the spawn table names a fish this reader cannot name";
                return std::nullopt;
            }
            out.species.push_back(std::move(s));
        }
        if (out.species.size() != 4) {
            error = "the fresh spawn table does not hold four species";
            return std::nullopt;
        }
    }
    for (Species& s : out.species) {
        for (int z = 0; z < kSizes; ++z) {
            const nlohmann::json r = record_json(db, kByName, "FishingSizeData_" + s.leaf + "_" + kSizeDataSuffix[z], 0, true);
            if (r.is_discarded() || !r.contains("SizeDetails")) {
                error = "content.db has no FishingSizeData_" + s.leaf + "_" + kSizeDataSuffix[z];
                return std::nullopt;
            }
            const auto& d = r["SizeDetails"];
            s.ranges[z] = SizeRange{number_of(d["MinimumLength"]), number_of(d["MaximumLength"]), number_of(d["MinimumWeight"]), number_of(d["MaximumWeight"])};
        }
    }

    // the lures
    {
        Stmt q(db, "SELECT i.guid, i.name, i.max_stack_size, i.stat_block_guid FROM item i JOIN item_equip_slot s ON s.item_guid = i.guid WHERE s.slot = 74 AND i.name LIKE 'Consumable_Fishing_Sport_Lure%' ORDER BY i.level, i.name");
        if (!q.ok()) {
            error = "content.db has no item tables";
            return std::nullopt;
        }
        while (sqlite3_step(q.s) == SQLITE_ROW) {
            Lure l;
            l.item = sqlite3_column_int64(q.s, 0);
            l.name = text_of(q.s, 1);
            l.max_stack = sqlite3_column_int(q.s, 2);
            const int64_t block = sqlite3_column_int64(q.s, 3);
            Stmt st(db, "SELECT stat_guid, common_min FROM stat_block_stat WHERE block_guid = ?1");
            if (!st.ok()) continue;
            sqlite3_bind_int64(st.s, 1, block);
            while (sqlite3_step(st.s) == SQLITE_ROW) {
                const int64_t g = sqlite3_column_int64(st.s, 0);
                const double v = sqlite3_column_double(st.s, 1);
                if (g == s_rate) l.hook_rate = v;
                else if (g == s_power) l.power = v;
                for (int z = 0; z < kSizes; ++z) {
                    if (g == s_size[z]) l.size[z] = v;
                }
                for (size_t k = 0; k < out.species.size() && k < 4; ++k) {
                    if (g == out.species[k].stat) l.species[k] = v;
                }
            }
            out.lures.push_back(std::move(l));
        }
        if (out.lures.empty()) {
            error = "content.db holds no lure in slot 74";
            return std::nullopt;
        }
    }

    // the chum
    {
        Stmt q(db, "SELECT item_guid FROM item_use WHERE cast_ability_guid = ?1");
        if (q.ok()) {
            sqlite3_bind_int64(q.s, 1, kGuidSportChum);
            while (sqlite3_step(q.s) == SQLITE_ROW) out.chum_items.push_back(sqlite3_column_int64(q.s, 0));
        }
        if (out.chum_items.empty()) {
            error = "no item of content.db casts Economy_SportFishingChum";
            return std::nullopt;
        }
    }

    // the sizes: health and regeneration, and the hook experience
    for (int z = 0; z < kSizes; ++z) {
        SizeStats& st = out.sizes[z];
        const nlohmann::json list = record_json(db, kByGuid, "", kSizeStatList[z], false);
        if (list.is_discarded() || !list.contains("StatIDs")) {
            error = std::string("content.db has no stat list for a ") + kSizeNames[z] + " sport fish";
            return std::nullopt;
        }
        for (const auto& e : list["StatIDs"]) {
            const int64_t g = e.contains("StatId") ? e["StatId"].value("Guid", int64_t(0)) : 0;
            const double v = number_of(e.value("ValueExpression", nlohmann::json("0")));
            if (g == kStatHealth) st.health = v;
            else if (g == kStatHealthRegeneration) st.regen = v;
        }
        st.hook_xp_table = kHookXpTable[z];
        const nlohmann::json table = record_json(db, kByGuid, "", kHookXpTable[z], false);
        if (table.is_discarded() || !table.contains("RewardDefContainers")) {
            error = std::string("content.db has no hook experience table for a ") + kSizeNames[z] + " sport fish";
            return std::nullopt;
        }
        for (const auto& c : table["RewardDefContainers"]) {
            for (const auto& r : c.value("Rewards", nlohmann::json::array())) {
                for (const auto& x : r.value("ExperienceRewards", nlohmann::json::array())) {
                    if (x.value("ExperienceType", std::string()) == "EExperienceContextType::Profession" && x.contains("ProfessionsId") && x["ProfessionsId"].value("Guid", int64_t(0)) == out.fishing) {
                        st.hook_xp += static_cast<int64_t>(number_of(x["ExperienceValue"]));
                    }
                }
            }
        }
        if (!(st.health > 0) || st.hook_xp <= 0) {
            error = std::string("the ") + kSizeNames[z] + " sport fish has no health or hook experience in content.db";
            return std::nullopt;
        }
    }

    // the moves: each FISH_Problem_* lasts and ticks as the data says (the five agree); the strain's stack limit snaps the line
    {
        Stmt q(db, "SELECT e.tick_timer, x.text, e.ignore_initial_tick FROM ab_effect e JOIN ab_expr x ON x.id = e.duration_expr WHERE e.guid = ?1");
        if (!q.ok()) {
            error = "content.db has no ab_effect table";
            return std::nullopt;
        }
        for (const Move& m : kMoves) {
            sqlite3_reset(q.s);
            sqlite3_bind_int64(q.s, 1, m.problem);
            if (sqlite3_step(q.s) != SQLITE_ROW) {
                error = std::string("content.db has no effect for the fish's move ") + m.name;
                return std::nullopt;
            }
            const double tick = sqlite3_column_double(q.s, 0);
            const double seconds = std::atof(text_of(q.s, 1).c_str());
            if (!(tick > 0) || !(seconds > 0) || sqlite3_column_int(q.s, 2) != 1 || (out.problem_seconds != 0 && (out.problem_seconds != seconds || out.problem_tick != tick))) {
                error = std::string("the fish's move ") + m.name + " does not last and tick like the others, or its first tick is not ignored";
                return std::nullopt;
            }
            out.problem_seconds = seconds;
            out.problem_tick = tick;
        }
        Stmt s(db, "SELECT global_stack_limit FROM ab_effect WHERE guid = ?1");
        if (!s.ok()) return std::nullopt;
        sqlite3_bind_int64(s.s, 1, kGuidStrain);
        if (sqlite3_step(s.s) != SQLITE_ROW || sqlite3_column_int(s.s, 0) <= 0) {
            error = "content.db has no stack limit for FISH_Strain";
            return std::nullopt;
        }
        out.strain_limit = sqlite3_column_int(s.s, 0);
    }

    // the ground: the set, its first member and the member instance's respawn time
    {
        Stmt q(db, "SELECT s.guid, m.instance_guid, m.x, m.y, i.respawn_time FROM npc_set s JOIN npc_set_member m ON m.set_guid = s.guid JOIN npc_instance i ON i.guid = m.instance_guid WHERE s.name = ?1 ORDER BY m.key LIMIT 1");
        if (!q.ok()) {
            error = "content.db has no npc_set tables";
            return std::nullopt;
        }
        sqlite3_bind_text(q.s, 1, kGroundSet, -1, SQLITE_STATIC);
        if (sqlite3_step(q.s) != SQLITE_ROW) {
            error = std::string("content.db has no population set ") + kGroundSet;
            return std::nullopt;
        }
        out.ground.set_name = kGroundSet;
        out.ground.set = sqlite3_column_int64(q.s, 0);
        out.ground.instance = sqlite3_column_int64(q.s, 1);
        out.ground.x = sqlite3_column_double(q.s, 2);
        out.ground.y = sqlite3_column_double(q.s, 3);
        out.ground.respawn_seconds = sqlite3_column_double(q.s, 4);
        if (!(out.ground.respawn_seconds > 0)) {
            error = "the fishing ground's instance has no respawn time";
            return std::nullopt;
        }
    }
    return out;
}

}  // namespace aoc::worldd::sportfish
