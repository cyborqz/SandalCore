// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  content/content_db.cpp
// ============================================================================
#include "content/content_db.h"

#include "content/craft_filter.h"

#include <nlohmann/json.hpp>
#include <sqlite3.h>
#include <spdlog/spdlog.h>
#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>

namespace aoc::worldd::content {

namespace {

/// A prepared statement, finalized on every path out.
class Stmt {
public:
    Stmt(sqlite3* db, const char* sql) { rc_ = sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr); }
    ~Stmt() { if (stmt_) sqlite3_finalize(stmt_); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;

    bool        ok() const { return rc_ == SQLITE_OK && stmt_ != nullptr; }
    sqlite3_stmt* get() const { return stmt_; }

private:
    sqlite3_stmt* stmt_ = nullptr;
    int           rc_ = SQLITE_OK;
};

std::string column_text(sqlite3_stmt* s, int col) {
    const unsigned char* t = sqlite3_column_text(s, col);
    return t ? std::string(reinterpret_cast<const char*>(t), static_cast<size_t>(sqlite3_column_bytes(s, col))) : std::string();
}

std::string db_message(sqlite3* db) {
    const char* m = sqlite3_errmsg(db);
    return m ? m : "unknown SQLite error";
}
// (C:Y:B) (CoA)

/// Each statement of the reader, so open() can prepare them once and fail on a missing table or column.
constexpr const char* kMetaSql = "SELECT key, value FROM meta";
constexpr const char* kClassSql = "SELECT guid, name, archetype_id FROM class WHERE archetype_id = ?1";
constexpr const char* kClassByNameSql = "SELECT guid, name, archetype_id FROM class WHERE name = ?1";
constexpr const char* kAttributesSql =
    "SELECT stat_guid, stat_name, value, rounding_ambiguous FROM class_stat_base "
    "WHERE class_guid = ?1 AND level = ?2 ORDER BY stat_guid";
// plan A7 (contentc version 2): the columns of schema.go's ability_runtime, effect_runtime, effect_stat_runtime, stamina_rule
constexpr const char* kAbilityRuntimeSql =
    "SELECT ability_guid, name, held_behavior, requires_out_of_combat, min_stamina, cost_stat_guid, cost_amount, "
    "cost_requires_moving, charge_interval, cooldown, triggers_cooldown, disable_during_cooldown, targets_self, effect_guid, "
    "montage_path, cancel_section FROM ability_runtime WHERE ability_guid = ?1";
constexpr const char* kEffectRuntimeSql =
    "SELECT effect_guid, name, infinite, duration, tick_timer, stops_regen_standing, stops_regen_moving, end_effect_guid, "
    "end_effect_duration FROM effect_runtime";
constexpr const char* kEffectStatSql =
    "SELECT effect_guid, stat_guid, source_stat_guid, factor, addend FROM effect_stat_runtime ORDER BY effect_guid, ord";
constexpr const char* kStaminaRuleSql = "SELECT value FROM stamina_rule WHERE key = ?1";
// plan B2 (contentc version 3): schema.go's item and item_equip_slot
constexpr const char* kItemSql = "SELECT guid, name, can_equip, occupies_all_equip_slots, default_quality, max_stack_size, max_durability, inv_w, inv_h, resource FROM item WHERE guid = ?1";
// Gathering stage 3 (contentc version 14): schema.go's resource_bag and resource_bag_cell
constexpr const char* kResourceBagSql = "SELECT def_guid, def_name, columns, rows, custom FROM resource_bag WHERE item_guid = ?1";
constexpr const char* kResourceBagCellSql = "SELECT col, row, value FROM resource_bag_cell WHERE def_guid = ?1 ORDER BY col, row";
// Gathering stage 3, "the pick-up popup" (contentc version 16): schema.go's item.display_name.  Not among the statements every file must answer: a file of version 15 has no such column
constexpr const char* kItemNameSql = "SELECT display_name FROM item WHERE guid = ?1";
// Bigger stacks in the gathering bags (contentc version 24): schema.go's item.stack_stats and bag_stack_mod (internal/content/currency.go).  Not among the statements every file must
// answer: a file of an older version has neither, and no stack grows then.
constexpr const char* kItemStackStatsSql = "SELECT stack_stats FROM item WHERE guid = ?1";
constexpr const char* kBagStackModSql =
    "SELECT tag, action, common_min, common_max, uncommon_min, uncommon_max, rare_min, rare_max, heroic_min, heroic_max, epic_min, epic_max, legendary_min, legendary_max, "
    "artifact_min, artifact_max FROM bag_stack_mod WHERE item_guid = ?1 ORDER BY stat_guid";
constexpr const char* kBagStackModTableSql = "SELECT name FROM sqlite_master WHERE type = 'table' AND name = 'bag_stack_mod'";
constexpr const char* kItemSlotsSql = "SELECT slot FROM item_equip_slot WHERE item_guid = ?1 ORDER BY ord";
constexpr const char* kItemRecordDataSql = "SELECT data FROM record WHERE guid = ?1 AND schema = 'ItemRecordBase' LIMIT 1";
// Item rarities, step 0: RarityMin and RarityMax (contentc version 19's item_vendor; not among the statements every file must answer: an older file holds no bound), an item's MaxDurability
// row (stat_block_stat: its Min and Max at each rarity) and a variation's Quality formula (item_variation, ab_expr)
constexpr const char* kRarityBoundsSql = "SELECT rarity_min, rarity_max FROM item_vendor WHERE item_guid = ?1";
constexpr const char* kStatRowSql =
    "SELECT common_min, common_max, uncommon_min, uncommon_max, rare_min, rare_max, heroic_min, heroic_max, epic_min, epic_max, "
    "legendary_min, legendary_max, artifact_min, artifact_max FROM stat_block_stat WHERE block_guid = ?1 AND stat_guid = ?2";
constexpr const char* kVariationQualitySql = "SELECT e.text FROM item_variation v JOIN ab_expr e ON e.id = v.quality_expr WHERE v.guid = ?1";
// plan B3 (contentc version 4): schema.go's stat_program, item (stat_block_guid, quality_curve_guid), quality_curve, stat_block_stat, item_set,
// item_tag, set_bonus and equip_slot
constexpr const char* kStatProgramSql = "SELECT version, mode, stats, classes, crc32, data FROM stat_program WHERE id = 1";
constexpr const char* kItemGearSql = "SELECT stat_block_guid, quality_curve_guid FROM item WHERE guid = ?1";
// Item rarities, step 1: the record's Level, which the item minimum of a listing fee multiplies (ItemRecordBase.Level, the item table since contentc 3)
constexpr const char* kItemLevelSql = "SELECT level FROM item WHERE guid = ?1";
constexpr const char* kQualityCurveSql = "SELECT ord, x, y FROM quality_curve WHERE guid = ?1 ORDER BY ord";
constexpr const char* kStatBlockSql =
    "SELECT stat_guid, common_min, common_max, uncommon_min, uncommon_max, rare_min, rare_max, heroic_min, heroic_max, epic_min, epic_max, "
    "legendary_min, legendary_max, artifact_min, artifact_max FROM stat_block_stat WHERE block_guid = ?1 ORDER BY stat_guid";
constexpr const char* kItemSetSql = "SELECT set_guid FROM item_set WHERE item_guid = ?1 ORDER BY ord";
// Crates, round 2 (contentc version 33): stat_def.display_pct and item_equipped_effect.  Not among the statements every file must answer: an older file has neither, and no stat is a percentage then.
constexpr const char* kPercentStatsSql = "SELECT guid FROM stat_def WHERE display_pct = 1";
constexpr const char* kEquippedEffectSql = "SELECT effect_guid, min_rarity, max_rarity, stacks FROM item_equipped_effect WHERE item_guid = ?1 ORDER BY ord";
constexpr const char* kItemTagSql = "SELECT tag FROM item_tag WHERE item_guid = ?1 ORDER BY ord";
constexpr const char* kSetBonusSql =
    "SELECT tier_ord, pieces, stat_guid, common, uncommon, rare, heroic, epic, legendary, artifact FROM set_bonus WHERE set_guid = ?1 "
    "ORDER BY tier_ord, bonus_ord";
constexpr const char* kEquipSlotSql = "SELECT slot, name FROM equip_slot";
// plan D1 (contentc version 5): schema.go's item_use, item_action, action_response, action_reward, reward_table, reward_item, reward_xp,
// leveling_type, leveling_curve, skill_auto_grant and skill_rank_stat_mod
constexpr const char* kItemUseSql = "SELECT item_guid, activation, consume_on_use, cooldown, disabled_in_combat, cast_ability_guid FROM item_use WHERE item_guid = ?1";
constexpr const char* kItemActionSql = "SELECT action_guid FROM item_action WHERE item_guid = ?1 ORDER BY ord";
constexpr const char* kItemHasTagSql = "SELECT 1 FROM item_tag WHERE item_guid = ?1 AND (tag = ?2 OR tag LIKE ?2 || '.%') LIMIT 1";
constexpr const char* kActionSql = "SELECT guid, name, response_type, class_guid, class_name, remove_up_to_quantity FROM action_response WHERE guid = ?1";
constexpr const char* kActionRewardSql = "SELECT reward_table_guid FROM action_reward WHERE action_guid = ?1 ORDER BY ord";
constexpr const char* kRewardTableSql = "SELECT guid, name, predicate, level_below, modelled FROM reward_table WHERE guid = ?1";
constexpr const char* kRewardItemSql = "SELECT item_guid, variation_guid, quantity FROM reward_item WHERE table_guid = ?1 ORDER BY ord";
constexpr const char* kRewardXpSql = "SELECT experience_type, target_level, margin, curve_guid, mult_stat_guid, expr, expression FROM reward_xp WHERE table_guid = ?1 ORDER BY ord";
// Gathering stage 2 (contentc version 13): schema.go's profession, certification_level and action_certification (internal/content/gather.go)
constexpr const char* kProfessionTableSql = "SELECT name FROM sqlite_master WHERE type = 'table' AND name IN ('profession', 'certification_level', 'action_certification')";
// Glint tiers (contentc version 24): schema.go's currency_tier and currency_def (internal/content/currency.go).  A file without them is an older one: no error, no tier change.
constexpr const char* kCurrencyTableSql = "SELECT name FROM sqlite_master WHERE type = 'table' AND name IN ('currency_tier', 'currency_def')";
constexpr const char* kCurrencyTierSql = "SELECT guid, name, max_base_quantity FROM currency_tier ORDER BY guid";
constexpr const char* kCurrencyDefSql = "SELECT guid, name, tier_guid, ord, item_guid, conversion_rate FROM currency_def ORDER BY tier_guid, ord, guid";
constexpr const char* kProfessionSql =
    "SELECT p.guid, p.name, p.category, p.leveling_type_guid, p.skill_tree_guid, l.name FROM profession p LEFT JOIN leveling_type l ON l.guid = p.leveling_type_guid ORDER BY p.guid";
constexpr const char* kCertificationSql =
    "SELECT guid, name, tier, min_level, max_level, has_max_allowable, max_allowable FROM certification_level ORDER BY tier";
constexpr const char* kCertificationActionSql = "SELECT action_guid, name, profession_guid, action FROM action_certification ORDER BY action_guid";
// The recipe items (contentc version 44): schema.go's item_learn (internal/content/recipes.go).  A file without the table is an older one: no recipe item is learned.
constexpr const char* kItemLearnTableSql = "SELECT name FROM sqlite_master WHERE type = 'table' AND name = 'item_learn'";
constexpr const char* kItemLearnSql = "SELECT recipe_guid, profession_guid, certification_guid FROM item_learn WHERE item_guid = ?1 ORDER BY ord";
// Gathering stage 2, "Harvesting": schema.go's gather_def, gather_tool and item_variation (internal/content/gather.go)
constexpr const char* kGatherTableSql = "SELECT name FROM sqlite_master WHERE type = 'table' AND name IN ('gather_def', 'gather_tool', 'item_variation')";
constexpr const char* kGatherDefSql =
    "SELECT guid, name, empty_duration, override_respawn, interaction_guid, interact_radius, interact_tolerance, allow_in_combat, profession_guid, tool_slot, cert_guid, "
    "cert_tier, base_duration, duration_expr, durability_expr, reward_guid FROM gather_def ORDER BY guid";
constexpr const char* kGatherToolSql =
    "SELECT item_guid, item_name, profession_guid, cert_guid, cert_tier, tool_slot, required_profession, required_cert FROM gather_tool ORDER BY item_guid";
constexpr const char* kItemVariationSql = "SELECT guid, quality_expr, durability_expr FROM item_variation ORDER BY guid";
// Gathering stage 3, "Foliage gathering": schema.go's foliage tables (internal/content/foliage.go)
constexpr const char* kFoliageTableSql = "SELECT name FROM sqlite_master WHERE type = 'table' AND name IN ('foliage_def', 'foliage_state', 'gather_interaction', 'gather_interaction_def')";
constexpr const char* kFoliageDefSql =
    "SELECT guid, name, empty_duration, dynamic_guid, paint_state, gatherable_state, min_state, max_state, state0_guid, state1_guid, state2_guid FROM foliage_def ORDER BY guid";
constexpr const char* kFoliageStateSql =
    "SELECT guid, name, lifecycle_duration, interaction_guid, override_distance, override_angle, collision_radius FROM foliage_state ORDER BY guid";
constexpr const char* kGatherInteractionSql =
    "SELECT guid, name, target_state, profession_guid, cert_guid, cert_tier, tool_slot, base_duration, duration_expr, durability_expr, reward_guid, interaction_guid, interact_radius, "
    "interact_tolerance, allow_in_combat FROM gather_interaction ORDER BY guid";
constexpr const char* kGatherInteractionDefSql =
    "SELECT interaction_guid, name, gather_guid, interact_radius, interact_tolerance, discovery_distance, allow_in_combat FROM gather_interaction_def ORDER BY interaction_guid";
constexpr const char* kLevelingTypeSql = "SELECT guid, name, experience_type, level_cap, uses_debt, xp_mult_stat_guid FROM leveling_type WHERE name = ?1";
constexpr const char* kLevelingCurveSql = "SELECT level, xp FROM leveling_curve WHERE type_guid = ?1 ORDER BY level";
constexpr const char* kLevelingNamesSql = "SELECT name FROM leveling_type WHERE experience_type = ?1 AND substr(name, 1, length(?2)) = ?2 ORDER BY guid";
constexpr const char* kStatCurveSql = "SELECT name, level, value, interp FROM stat_curve WHERE guid = ?1 ORDER BY ord";
constexpr const char* kAutoGrantSql =
    "SELECT tree_guid, tree_name, leveling_type_guid, node_guid, node_name, level_requirement, skill_guid, skill_name, rank_guid, effect_guid "
    "FROM skill_auto_grant WHERE leveling_type_guid = ?1 ORDER BY level_requirement, node_guid";
constexpr const char* kRankModSql = "SELECT stat_guid, stat_name, value FROM skill_rank_stat_mod WHERE rank_guid = ?1 ORDER BY ord";
// plan D1, stage 2: the talents
constexpr const char* kTreeSql = "SELECT guid, name, kind, leveling_type_guid, class_guid, weapon_line_guid FROM skill_tree ORDER BY guid";
constexpr const char* kNodeSql =
    "SELECT tree_guid, node_guid, ord, name, skill_guid, skill_name, level_requirement, point_requirement, auto_granted, auto_hotbar, all_required, opt, slot_guid "
    "FROM skill_node ORDER BY tree_guid, ord, opt";
constexpr const char* kRequireSql = "SELECT tree_guid, node_guid, ord, skill_guid, slot_node_guid FROM skill_node_require ORDER BY tree_guid, node_guid, ord";
constexpr const char* kExclusiveSql = "SELECT tree_guid, node_guid, ord, skill_guid FROM skill_node_exclusive ORDER BY tree_guid, node_guid, ord";
constexpr const char* kSkillRankSql =
    "SELECT skill_guid, ord, rank_guid, name, ability_guid, ability_name, effect_guid, effect_name, effect_infinite, effect_duration "
    "FROM skill_rank ORDER BY skill_guid, ord";
constexpr const char* kRankCostSql = "SELECT rank_guid, ord, point_type_guid, quantity FROM skill_rank_cost ORDER BY rank_guid, ord";
constexpr const char* kAllRankModSql = "SELECT rank_guid, stat_guid, stat_name, value FROM skill_rank_stat_mod ORDER BY rank_guid, ord";
constexpr const char* kPointTypeSql = "SELECT guid, name FROM skill_point_type";
constexpr const char* kLevelingPointSql = "SELECT type_guid, level, point_type_guid, quantity FROM leveling_point";
constexpr const char* kItemWeaponSql = "SELECT attack_ability_guid, skill_line_guid, skill_line_name FROM item_weapon WHERE item_guid = ?1";

/// Plan B3 review fix (b): the Go readers refuse a value of another storage class than the column's (a REAL where an INTEGER
/// belongs, a TEXT in a REAL column); the C++ readers coerced. These read a column only when SQLite holds it as that class.
bool column_is_int(sqlite3_stmt* s, int col) { return sqlite3_column_type(s, col) == SQLITE_INTEGER; }
bool column_is_real(sqlite3_stmt* s, int col) {
    const int t = sqlite3_column_type(s, col);
    return t == SQLITE_FLOAT || t == SQLITE_INTEGER;   // an INTEGER is a whole REAL: SQLite stores 1.0 as 1
}
bool column_is_text(sqlite3_stmt* s, int col) { return sqlite3_column_type(s, col) == SQLITE_TEXT; }
// C | Y | B captures, CoA code

/// Item rarities, step 0: RarityMin and RarityMax of an item, as rarity ordinals.  A file without item_vendor (older than contentc 19), or an item without a row, holds no bound (0 to 6).
void read_rarity_bounds(sqlite3* db, int64_t guid, items::ItemRarityFacts& out) {
    Stmt q(db, kRarityBoundsSql);
    if (!q.ok()) return;
    sqlite3_bind_int64(q.get(), 1, guid);
    if (sqlite3_step(q.get()) != SQLITE_ROW || !column_is_int(q.get(), 0) || !column_is_int(q.get(), 1)) return;
    out.rarity_min = static_cast<int>(std::clamp<int64_t>(sqlite3_column_int64(q.get(), 0), 0, items::kRarityCount - 1));
    out.rarity_max = static_cast<int>(std::clamp<int64_t>(sqlite3_column_int64(q.get(), 1), 0, items::kRarityCount - 1));
}

/// Item rarities, step 0: the rows of a quality curve into the facts.  A curve that does not hold exactly the seven rarities in order, as numbers, is no curve (the item reads its RarityMin).
void read_quality_curve(sqlite3* db, int64_t curve, items::ItemRarityFacts& out) {
    out.has_curve = false;
    if (curve == 0) return;
    Stmt q(db, kQualityCurveSql);
    if (!q.ok()) return;
    sqlite3_bind_int64(q.get(), 1, curve);
    std::array<items::QualityBand, items::kRarityCount> bands{};
    int n = 0, step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        if (n >= items::kRarityCount || !column_is_int(q.get(), 0) || sqlite3_column_int64(q.get(), 0) != n || !column_is_real(q.get(), 1) || !column_is_real(q.get(), 2)) return;
        bands[static_cast<size_t>(n)] = {sqlite3_column_double(q.get(), 1), sqlite3_column_double(q.get(), 2)};
        ++n;
    }
    if (step != SQLITE_DONE || n != items::kRarityCount) return;
    out.bands = bands;
    out.has_curve = true;
}

/// Item rarities, step 0: what the rarity rule needs of an item record: its quality curve, RarityMin and RarityMax, and its MaxDurability row; and the record's Level, which the item
/// minimum of a Marketplace listing fee multiplies.  Nothing here fails the record: an item the tables cannot answer for reads the common rules (no bound, no durability stat, Level 1).
void read_item_rarity(sqlite3* db, int64_t guid, ItemRecord& rec) {
    {
        Stmt q(db, kItemLevelSql);
        if (q.ok()) {
            sqlite3_bind_int64(q.get(), 1, guid);
            if (sqlite3_step(q.get()) == SQLITE_ROW && column_is_int(q.get(), 0)) {
                rec.level = static_cast<int32_t>(std::clamp<int64_t>(sqlite3_column_int64(q.get(), 0), 0, std::numeric_limits<int32_t>::max()));
            }
        }
    }
    int64_t block = 0, curve = 0;
    {
        Stmt q(db, kItemGearSql);
        if (!q.ok()) return;
        sqlite3_bind_int64(q.get(), 1, guid);
        if (sqlite3_step(q.get()) != SQLITE_ROW) return;
        if (column_is_int(q.get(), 0)) block = sqlite3_column_int64(q.get(), 0);
        if (column_is_int(q.get(), 1)) curve = sqlite3_column_int64(q.get(), 1);
    }
    read_rarity_bounds(db, guid, rec);
    read_quality_curve(db, curve, rec);
    if (block == 0) return;
    Stmt q(db, kStatRowSql);
    if (!q.ok()) return;
    sqlite3_bind_int64(q.get(), 1, block);
    sqlite3_bind_int64(q.get(), 2, items::kMaxDurabilityStat);
    if (sqlite3_step(q.get()) != SQLITE_ROW) return;
    items::RarityRange row;
    for (int r = 0; r < items::kRarityCount; ++r) {
        if (!column_is_real(q.get(), 2 * r) || !column_is_real(q.get(), 2 * r + 1)) return;
        row.min[static_cast<size_t>(r)] = sqlite3_column_double(q.get(), 2 * r);
        row.max[static_cast<size_t>(r)] = sqlite3_column_double(q.get(), 2 * r + 1);
    }
    rec.durability_stat = row;
}

/// Bigger stacks in the gathering bags: whether the record's stack grows with the bag that holds it (item.stack_stats), and, for such an item, its gameplay tags (item_tag).  A file
/// without the column or the table reads no item as one.
void read_item_stack_stats(sqlite3* db, int64_t guid, ItemRecord& rec) {
    {
        Stmt q(db, kItemStackStatsSql);
        if (!q.ok()) return;
        sqlite3_bind_int64(q.get(), 1, guid);
        if (sqlite3_step(q.get()) != SQLITE_ROW || !column_is_int(q.get(), 0)) return;
        rec.stack_stats = sqlite3_column_int64(q.get(), 0) == 1;
    }
    if (!rec.stack_stats) return;
    Stmt q(db, kItemTagSql);
    if (!q.ok()) {
        rec.stack_stats = false;
        return;
    }
    sqlite3_bind_int64(q.get(), 1, guid);
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) rec.tags.push_back(column_text(q.get(), 0));
    if (step != SQLITE_DONE) {
        rec.stack_stats = false;   // tags that cannot be read to the end match no bag's modifier: the stack keeps its own max
        rec.tags.clear();
    }
}

/// Inflates a `record.data` blob (raw JSON or gzip-compressed JSON, capped at 1 MB) into a parsed JSON object.
std::optional<nlohmann::json> decode_record_json(sqlite3_stmt* stmt, int col) {
    constexpr size_t kMaxInflatedBytes = 1024 * 1024;
    const void* blob = sqlite3_column_blob(stmt, col);
    const int n = sqlite3_column_bytes(stmt, col);
    if (!blob || n <= 0) return std::nullopt;
    const auto* bytes = static_cast<const uint8_t*>(blob);
    std::string payload;
    if (n >= 2 && bytes[0] == 0x1fu && bytes[1] == 0x8bu) {
        z_stream zs{};
        zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(bytes));
        zs.avail_in = static_cast<uInt>(n);
        if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) return std::nullopt;
        uint8_t chunk[16384];
        int rc = Z_OK;
        while (rc == Z_OK) {
            zs.next_out = chunk;
            zs.avail_out = static_cast<uInt>(sizeof(chunk));
            rc = inflate(&zs, Z_NO_FLUSH);
            const size_t produced = sizeof(chunk) - zs.avail_out;
            if (payload.size() + produced > kMaxInflatedBytes) {
                inflateEnd(&zs);
                return std::nullopt;
            }
            if (produced > 0) payload.append(reinterpret_cast<const char*>(chunk), produced);
            if (rc == Z_OK && zs.avail_in == 0 && produced == 0) break;
        }
        inflateEnd(&zs);
        if (rc != Z_STREAM_END) return std::nullopt;
    } else {
        if (static_cast<size_t>(n) > kMaxInflatedBytes) return std::nullopt;
        payload.assign(reinterpret_cast<const char*>(bytes), static_cast<size_t>(n));
    }
    nlohmann::json j = nlohmann::json::parse(payload, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return std::nullopt;
    return j;
}

/// Reads ItemRecordBase.Tradeable from content.db's `record` table (gzip-inflated JSON, capped at 1 MB).
/// Leaves `out_tradeable` unchanged (default true) if the table/row is absent or unreadable.
void read_item_tradeable(sqlite3* db, int64_t guid, bool& out_tradeable) {
    Stmt q(db, kItemRecordDataSql);
    if (!q.ok()) return;
    sqlite3_bind_int64(q.get(), 1, guid);
    if (sqlite3_step(q.get()) != SQLITE_ROW) return;
    const auto j = decode_record_json(q.get(), 0);
    if (!j) return;
    if (const auto it = j->find("Tradeable"); it != j->end() && it->is_boolean()) {
        out_tradeable = it->get<bool>();
    }
}

}  // namespace

ContentDb::ContentDb(ContentDb&& other) noexcept
    : db_(std::exchange(other.db_, nullptr)), path_(std::move(other.path_)), meta_(std::move(other.meta_)), percent_stats_(std::move(other.percent_stats_)) {}

ContentDb& ContentDb::operator=(ContentDb&& other) noexcept {
    if (this != &other) {
        if (db_) sqlite3_close(db_);
        db_ = std::exchange(other.db_, nullptr);
        path_ = std::move(other.path_);
        meta_ = std::move(other.meta_);
        percent_stats_ = std::move(other.percent_stats_);
    }
    return *this;
}

ContentDb::~ContentDb() {
    if (db_) sqlite3_close(db_);
}

std::optional<ContentDb> ContentDb::open(const std::string& path, std::string& error) {
    std::error_code ec;
    // the path is UTF-8, as SQLite takes it
    const std::filesystem::path fs_path(std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size()));
    if (!std::filesystem::is_regular_file(fs_path, ec)) {
        // SQLite would also refuse (READONLY never creates), but its message ("unable to open database file") names nothing.
        error = "content.db not found at " + path + " (build it with: cd services && go run ./cmd/contentc)";
        return std::nullopt;
    }

    ContentDb c;
    c.path_ = path;
    // READONLY: never creates, never writes. FULLMUTEX: one connection may be used from several threads.
    const int rc = sqlite3_open_v2(path.c_str(), &c.db_, SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX, nullptr);
    if (rc != SQLITE_OK) {
        error = "cannot open " + path + ": " + (c.db_ ? db_message(c.db_) : std::string("out of memory"));
        return std::nullopt;     // ~ContentDb closes the handle
    }

    // meta: what the file is.
    std::map<std::string, std::string> meta;
    {
        Stmt q(c.db_, kMetaSql);
        if (!q.ok()) {
            error = path + " is not a content.db: " + db_message(c.db_);
            return std::nullopt;
        }
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) meta[column_text(q.get(), 0)] = column_text(q.get(), 1);
        if (step != SQLITE_DONE) {
            error = path + " cannot be read: " + db_message(c.db_);
            return std::nullopt;
        }
    }
    const auto get = [&](const char* key) -> const std::string* {
        const auto it = meta.find(key);
        return it == meta.end() ? nullptr : &it->second;
    };
    const std::string* version = get("schema_version");
    if (!version || *version != std::to_string(kSchemaVersion)) {
        error = path + " has schema_version " + (version ? "'" + *version + "'" : std::string("(none)")) +
                ", this worldd reads " + std::to_string(kSchemaVersion);
        return std::nullopt;
    }
    const std::string* contentc = get("contentc.version");
    const std::string* sha = get("source.dbc.sha256");
    if (!contentc || !sha) {
        error = path + " has no contentc.version or source.dbc.sha256 in meta: it was not written by contentc";
        return std::nullopt;
    }
    // plan B3: the stat program and the item stat tables are contentc version 4's; an older file says so and how to get a newer
    {
        char* end = nullptr;
        const long v = std::strtol(contentc->c_str(), &end, 10);
        if (contentc->empty() || end != contentc->c_str() + contentc->size()) {
            error = path + " has contentc.version '" + *contentc + "', which is no number: it was not written by contentc";
            return std::nullopt;
        }
        if (v < kMinContentcVersion) {
            error = path + " was built by contentc version " + *contentc + ", this worldd reads version " + std::to_string(kMinContentcVersion) +
                    " or later (the city nodes, contentc version 12): rebuild it with this checkout's contentc: "
                    "cd services && go run ./cmd/contentc";
            return std::nullopt;
        }
    }
    c.meta_.schema_version = kSchemaVersion;
    c.meta_.contentc_version = *contentc;
    c.meta_.source_dbc_sha256 = *sha;
    if (const std::string* built = get("built_at")) c.meta_.built_at = *built;
// [C.Y.B + CoA]

    // The tables and columns the queries use: a file of another shape fails here, not at the first login.
    for (const char* sql : {kClassSql, kClassByNameSql, kAttributesSql, kAbilityRuntimeSql, kEffectRuntimeSql, kEffectStatSql, kStaminaRuleSql, kItemSql,
                            kItemSlotsSql, kStatProgramSql, kItemGearSql, kQualityCurveSql, kStatBlockSql, kItemSetSql, kItemTagSql, kSetBonusSql,
                            kEquipSlotSql, kItemUseSql, kItemActionSql, kActionSql, kActionRewardSql, kRewardTableSql, kRewardItemSql, kRewardXpSql,
                            kLevelingTypeSql, kLevelingCurveSql, kAutoGrantSql, kRankModSql, kTreeSql, kNodeSql, kRequireSql, kExclusiveSql, kSkillRankSql,
                            kRankCostSql, kAllRankModSql, kPointTypeSql, kLevelingPointSql, kItemWeaponSql, kResourceBagSql, kResourceBagCellSql}) {
        Stmt q(c.db_, sql);
        if (!q.ok()) {
            error = path + " does not have the tables this worldd reads: " + db_message(c.db_) +
                    " (rebuild it with this checkout's contentc: cd services && go run ./cmd/contentc)";
            return std::nullopt;
        }
    }

    c.load_percent_stats();
    spdlog::info("[content] {}: contentc version {}, built from the design database sha256 {}{}", path, c.meta_.contentc_version,
                 c.meta_.source_dbc_sha256, c.meta_.built_at.empty() ? "" : (", built " + c.meta_.built_at));
    return std::optional<ContentDb>(std::move(c));
}

std::optional<ClassRecord> ContentDb::class_for_archetype(int64_t archetype_id, std::string& error) const {
    Stmt q(db_, kClassSql);
    if (!q.ok()) {
        error = "content.db class query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_bind_int64(q.get(), 1, archetype_id);
    const int step = sqlite3_step(q.get());
    if (step == SQLITE_ROW) {
        ClassRecord r;
        r.guid = sqlite3_column_int64(q.get(), 0);
        r.name = column_text(q.get(), 1);
        r.archetype_id = sqlite3_column_int64(q.get(), 2);
        return r;
    }
    if (step == SQLITE_DONE) {
        error = "no player class has archetype id " + std::to_string(archetype_id) + " in content.db";
    } else {
        error = "content.db class query failed: " + db_message(db_);
    }
    return std::nullopt;
}

std::optional<ClassRecord> ContentDb::class_for_name(const std::string& name, std::string& error) const {
    Stmt q(db_, kClassByNameSql);
    if (!q.ok()) {
        error = "content.db class query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_bind_text(q.get(), 1, name.c_str(), static_cast<int>(name.size()), SQLITE_TRANSIENT);
    const int step = sqlite3_step(q.get());
    if (step == SQLITE_ROW) {
        ClassRecord r;
        r.guid = sqlite3_column_int64(q.get(), 0);
        r.name = column_text(q.get(), 1);
        r.archetype_id = sqlite3_column_int64(q.get(), 2);
        return r;
    }
    if (step == SQLITE_DONE) {
        error = "no player class named '" + name + "' in content.db";
    } else {
        error = "content.db class query failed: " + db_message(db_);
    }
    return std::nullopt;
}

std::optional<std::vector<PrimaryAttribute>> ContentDb::primary_attributes(int64_t class_guid, int level, std::string& error) const {
    Stmt q(db_, kAttributesSql);
    if (!q.ok()) {
        error = "content.db attribute query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_bind_int64(q.get(), 1, class_guid);
    sqlite3_bind_int(q.get(), 2, level);
    std::vector<PrimaryAttribute> out;
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        PrimaryAttribute a;
        a.stat_guid = sqlite3_column_int64(q.get(), 0);
        a.stat_name = column_text(q.get(), 1);
        a.value = sqlite3_column_double(q.get(), 2);
        a.rounding_ambiguous = sqlite3_column_int(q.get(), 3) != 0;
        out.push_back(std::move(a));
    }
    if (step != SQLITE_DONE) {
        error = "content.db attribute query failed: " + db_message(db_);
        return std::nullopt;
    }
    if (out.empty()) {
        error = "content.db has no primary attributes for class " + std::to_string(class_guid) + " at level " + std::to_string(level) +
                " (it covers levels " + std::to_string(kMinLevel) + " to " + std::to_string(kMaxLevel) + ")";
        return std::nullopt;
    }
    return out;
}

namespace {
// C-O-A + C-Y-B

/// The shortest interval the runtime accepts for a charge or a regeneration tick: an interval of a few microseconds would make
/// one tick of the runtime's clock run millions of timers (a file built by hand, not contentc's: the real ones are 0.25 s and 1 s).
constexpr double kMinInterval = 0.01;

Held held_of(const std::string& s, bool* known) {
    *known = true;
    if (s == "Smart") return Held::Smart;
    if (s == "Toggle") return Held::Toggle;
    if (s == "Naive") return Held::Naive;
    *known = false;
    return Held::Naive;
}

}  // namespace

std::optional<AbilityRules> ContentDb::ability_rules(std::string& error) const {
    AbilityRules out;
    const auto fail = [&](std::string why) {
        error = "content.db's ability runtime rows are not what this worldd runs: " + std::move(why) +
                " (rebuild it with this checkout's contentc: cd services && go run ./cmd/contentc)";
        return std::nullopt;
    };
    for (AbilityRule* rule : {&out.sprint, &out.dodge, &out.rest}) {
        const int64_t guid = rule == &out.sprint ? kGuidSprint : rule == &out.dodge ? kGuidDodge : kGuidRest;
        Stmt q(db_, kAbilityRuntimeSql);
        if (!q.ok()) return fail(db_message(db_));
        sqlite3_bind_int64(q.get(), 1, guid);
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_DONE) return fail("no ability_runtime row for ability " + std::to_string(guid));
        if (step != SQLITE_ROW) return fail(db_message(db_));
        sqlite3_stmt* s = q.get();
        rule->guid = sqlite3_column_int64(s, 0);
        rule->name = column_text(s, 1);
        bool known = false;
        rule->held = held_of(column_text(s, 2), &known);
        if (!known) return fail(rule->name + " has held_behavior " + column_text(s, 2));
        rule->requires_out_of_combat = sqlite3_column_int(s, 3) != 0;
        rule->min_stamina = sqlite3_column_double(s, 4);
        rule->cost_stat_guid = sqlite3_column_int64(s, 5);
        rule->cost_amount = sqlite3_column_double(s, 6);
        rule->cost_requires_moving = sqlite3_column_int(s, 7) != 0;
        rule->charge_interval = sqlite3_column_double(s, 8);
        rule->cooldown = sqlite3_column_double(s, 9);
        rule->triggers_cooldown = sqlite3_column_int(s, 10) != 0;
        rule->disable_during_cooldown = sqlite3_column_int(s, 11) != 0;
        rule->targets_self = sqlite3_column_int(s, 12) != 0;
        rule->effect_guid = sqlite3_column_int64(s, 13);
        rule->montage_path = column_text(s, 14);
        rule->cancel_section = column_text(s, 15);
    }
    {
        Stmt q(db_, kEffectRuntimeSql);
        if (!q.ok()) return fail(db_message(db_));
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            EffectRule e;
            e.guid = sqlite3_column_int64(s, 0);
            e.name = column_text(s, 1);
            e.infinite = sqlite3_column_int(s, 2) != 0;
            e.duration = sqlite3_column_double(s, 3);
            e.tick_timer = sqlite3_column_double(s, 4);
            e.stops_regen_standing = sqlite3_column_int(s, 5) != 0;
            e.stops_regen_moving = sqlite3_column_int(s, 6) != 0;
            e.end_effect_guid = sqlite3_column_int64(s, 7);
            e.end_effect_duration = sqlite3_column_double(s, 8);
            out.effects[e.guid] = std::move(e);
        }
        if (step != SQLITE_DONE) return fail(db_message(db_));
    }
    {
        Stmt q(db_, kEffectStatSql);
        if (!q.ok()) return fail(db_message(db_));
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            const auto it = out.effects.find(sqlite3_column_int64(s, 0));
            if (it == out.effects.end()) continue;   // the mods of an effect worldd does not run
            StatMod m;
            m.stat_guid = sqlite3_column_int64(s, 1);
            m.source_stat_guid = sqlite3_column_int64(s, 2);
            m.factor = sqlite3_column_double(s, 3);
            m.addend = sqlite3_column_double(s, 4);
            it->second.stat_mods.push_back(m);
        }
        if (step != SQLITE_DONE) return fail(db_message(db_));
    }
    const auto rule_number = [&](const char* key, double* into) -> bool {
        Stmt q(db_, kStaminaRuleSql);
        if (!q.ok()) return false;
        sqlite3_bind_text(q.get(), 1, key, -1, SQLITE_STATIC);
        if (sqlite3_step(q.get()) != SQLITE_ROW) return false;
        const std::string v = column_text(q.get(), 0);
        char* end = nullptr;
        const double d = std::strtod(v.c_str(), &end);
        if (v.empty() || end != v.c_str() + v.size()) return false;
        *into = d;
        return true;
    };
    if (!rule_number("stat_regen_time", &out.stat_regen_time)) return fail("no number for the stamina rule stat_regen_time");
    if (!rule_number("regen.rate_enabled", &out.regen_rate)) return fail("no number for the stamina rule regen.rate_enabled");
// Cyb - C | O | A

    // What the runtime relies on, so that a file it cannot run is refused at startup and not in the middle of a sprint.
    const AbilityRule& s = out.sprint;
    const AbilityRule& d = out.dodge;
    const AbilityRule& r = out.rest;
    if (s.held != Held::Smart || s.cost_stat_guid != kGuidStamina || !(s.cost_amount > 0) || !s.cost_requires_moving ||
        !(s.charge_interval >= kMinInterval) || !(s.min_stamina > 0) || s.effect_guid == 0) {
        return fail("the Sprint is not a held ability that charges Stamina while moving, on an interval (at least " +
                    std::to_string(kMinInterval) + " s), from a minimum");
    }
    if (d.held != Held::Naive || d.cost_stat_guid != kGuidStamina || !(d.cost_amount > 0) || d.cost_requires_moving ||
        d.charge_interval != 0 || !(d.cooldown > 0) || !d.triggers_cooldown || d.effect_guid == 0) {
        return fail("the Dodge is not a plain ability that charges Stamina once and starts a cooldown");
    }
    if (r.held != Held::Toggle || r.cost_stat_guid != 0 || r.effect_guid == 0 || !r.targets_self) {
        return fail("the Rest is not a free toggle with an effect, on the caster");
    }
    if (!(out.stat_regen_time >= kMinInterval) || !(out.regen_rate > 0)) {
        return fail("the Stamina regeneration is not a positive rate on an interval of at least " + std::to_string(kMinInterval) + " s");
    }
    for (const AbilityRule* a : {&s, &d, &r}) {
        const EffectRule* e = out.effect(a->effect_guid);
        if (!e) return fail(a->name + " applies effect " + std::to_string(a->effect_guid) + ", which has no effect_runtime row");
        if (e->end_effect_guid != 0 && (!out.effect(e->end_effect_guid) || !(e->end_effect_duration > 0))) {
            return fail(e->name + "'s End hit applies effect " + std::to_string(e->end_effect_guid) + " for no time or with no row");
        }
        if (!e->infinite && !(e->duration > 0)) return fail(e->name + " is finite with no duration");
    }
    return out;
}

std::optional<ItemRecord> ContentDb::item(int64_t guid, std::string& error) const {
    error.clear();
    ItemRecord rec;
    {
        Stmt q(db_, kItemSql);
        if (!q.ok()) {
            error = "content.db item query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, guid);
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_DONE) return std::nullopt;   // no such item: not an error of the file
        if (step != SQLITE_ROW) {
            error = "content.db item query failed: " + db_message(db_);
            return std::nullopt;
        }
        rec.guid = sqlite3_column_int64(q.get(), 0);
        rec.name = column_text(q.get(), 1);
        rec.can_equip = sqlite3_column_int(q.get(), 2) != 0;
        rec.occupies_all_equip_slots = sqlite3_column_int(q.get(), 3) != 0;
        // plan D1: what a fresh instance is; a column of another storage class is a file this contentc did not write
        if (!column_is_int(q.get(), 4) || !column_is_int(q.get(), 5) || !column_is_real(q.get(), 6)) {
            error = "content.db item " + std::to_string(guid) + " has a default_quality, max_stack_size or max_durability of the wrong storage class";
            return std::nullopt;
        }
        // (six resource reagents of the design data -- the Ashlar ones and the sugar cane seeds -- have a DefaultQuality of -3 or -2, a marker no instance can hold: a fresh instance of
        // them takes quality 1, which is what a harvest did for a record it could not read; without this they were unknown records and went to the Backpack, which the client refuses)
        const int64_t quality = std::max<int64_t>(1, sqlite3_column_int64(q.get(), 4)), stack = sqlite3_column_int64(q.get(), 5);
        rec.has_quality = sqlite3_column_int64(q.get(), 4) >= 1;
        if (quality > 200 || stack < 1 || stack > 1000000) {
            error = "content.db item " + std::to_string(guid) + " has default_quality " + std::to_string(quality) + " or max_stack_size " + std::to_string(stack) +
                    " outside the character service's ranges";
            return std::nullopt;
        }
        rec.default_quality = static_cast<int32_t>(quality);
        rec.max_stack_size = static_cast<int32_t>(stack);
        rec.max_durability = sqlite3_column_double(q.get(), 6);
        // Gathering stage 3: the dimension an item takes in a resource container and whether it is stored there
        if (!column_is_int(q.get(), 7) || !column_is_int(q.get(), 8) || !column_is_int(q.get(), 9)) {
            error = "content.db item " + std::to_string(guid) + " has an inv_w, inv_h or resource of the wrong storage class";
            return std::nullopt;
        }
        const int64_t w = sqlite3_column_int64(q.get(), 7), h = sqlite3_column_int64(q.get(), 8), resource = sqlite3_column_int64(q.get(), 9);
        if (w < 1 || w > 255 || h < 1 || h > 255 || (resource != 0 && resource != 1)) {
            error = "content.db item " + std::to_string(guid) + " has the dimension " + std::to_string(w) + " x " + std::to_string(h) + " or the resource flag " +
                    std::to_string(resource) + ", which contentc does not write";
            return std::nullopt;
        }
        rec.inv_w = static_cast<int32_t>(w);
        rec.inv_h = static_cast<int32_t>(h);
        rec.resource = resource == 1;
    }
    {   // the display name (contentc version 16); a file without the column keeps it empty
        Stmt q(db_, kItemNameSql);
        if (q.ok()) {
            sqlite3_bind_int64(q.get(), 1, guid);
            if (sqlite3_step(q.get()) == SQLITE_ROW) rec.display_name = column_text(q.get(), 0);
        }
    }
    {   // Quests, "the Quest bag" (contentc version 36's quest_item): the items whose record says Quest; a file without the table reads no item as one
        Stmt q(db_, "SELECT 1 FROM quest_item WHERE item_guid = ?1");
        if (q.ok()) {
            sqlite3_bind_int64(q.get(), 1, guid);
            rec.quest = sqlite3_step(q.get()) == SQLITE_ROW;
        }
    }
    read_item_tradeable(db_, guid, rec.tradeable);
    read_item_stack_stats(db_, guid, rec);   // bigger stacks in the gathering bags: stack_stats and, for such an item, its gameplay tags
    read_item_rarity(db_, guid, rec);   // item rarities, step 0: its quality curve, RarityMin..RarityMax and MaxDurability row
    Stmt q(db_, kItemSlotsSql);
    if (!q.ok()) {
        error = "content.db item slot query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_bind_int64(q.get(), 1, guid);
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        const int slot = sqlite3_column_int(q.get(), 0);
        if (slot < 0 || slot > 255) {
            error = "content.db item " + std::to_string(guid) + " has the equip slot " + std::to_string(slot) + ", which is no EEquipSlot";
            return std::nullopt;
        }
        rec.equip_slots.push_back(static_cast<uint8_t>(slot));
    }
    if (step != SQLITE_DONE) {
        error = "content.db item slot query failed: " + db_message(db_);
        return std::nullopt;
    }
    return rec;
}
// (C | O | A ~ C.Y.B)

// ---- Gathering stage 3: the resource bags ------------------------------------------------------------------------------------

std::vector<BagStackMod> ContentDb::bag_stack_mods(int64_t item_guid, std::string& error) const {
    error.clear();
    std::vector<BagStackMod> out;
    Stmt q(db_, kBagStackModSql);
    if (!q.ok()) {
        const std::string why = db_message(db_);
        Stmt t(db_, kBagStackModTableSql);
        if (t.ok() && sqlite3_step(t.get()) == SQLITE_ROW) error = "content.db bag stack-size query failed: " + why;   // the table is there: the query is what failed
        return out;                                                                                                 // else a file older than contentc version 24: no bag raises a stack
    }
    sqlite3_bind_int64(q.get(), 1, item_guid);
    const auto bad = [&](const std::string& what) {
        error = "content.db's bag " + std::to_string(item_guid) + " has a stack-size stat " + what;
        out.clear();
        return out;
    };
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        sqlite3_stmt* s = q.get();
        if (!column_is_text(s, 0) || !column_is_int(s, 1)) return bad("whose tag is not text or whose action is not an integer");
        BagStackMod m;
        m.tag = column_text(s, 0);
        const int64_t action = sqlite3_column_int64(s, 1);
        if (m.tag.empty()) return bad("with no tag");
        if (action != 0 && action != 1) return bad("with the action " + std::to_string(action) + " (0 adds and 1 multiplies)");
        m.action = static_cast<uint8_t>(action);
        for (int r = 0; r < items::kRarityCount; ++r) {
            if (!column_is_real(s, 2 + 2 * r) || !column_is_real(s, 3 + 2 * r)) return bad("with a value that is not a number");
            const double lo = sqlite3_column_double(s, 2 + 2 * r), hi = sqlite3_column_double(s, 3 + 2 * r);
            if (!std::isfinite(lo) || !std::isfinite(hi)) return bad("with a value that is not a number");
            m.values.min[static_cast<size_t>(r)] = lo;
            m.values.max[static_cast<size_t>(r)] = hi;
        }
        out.push_back(std::move(m));
    }
    if (step != SQLITE_DONE) {
        error = "content.db bag stack-size query failed: " + db_message(db_);
        out.clear();
    }
    return out;
}

std::optional<ResourceBagRecord> ContentDb::resource_bag(int64_t item_guid, std::string& error) const {
    error.clear();
    ResourceBagRecord bag;
    bag.item = item_guid;
    {
        Stmt q(db_, kResourceBagSql);
        if (!q.ok()) {
            error = "content.db resource bag query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, item_guid);
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_DONE) return std::nullopt;   // no such bag: not an error of the file
        if (step != SQLITE_ROW) {
            error = "content.db resource bag query failed: " + db_message(db_);
            return std::nullopt;
        }
        if (!column_is_int(q.get(), 0) || !column_is_text(q.get(), 1) || !column_is_int(q.get(), 2) || !column_is_int(q.get(), 3) || !column_is_int(q.get(), 4)) {
            error = "content.db resource bag " + std::to_string(item_guid) + " has a column of the wrong storage class";
            return std::nullopt;
        }
        const int64_t columns = sqlite3_column_int64(q.get(), 2), rows = sqlite3_column_int64(q.get(), 3);
        if (columns < 1 || rows < 1 || columns * rows > 255) {
            error = "content.db resource bag " + std::to_string(item_guid) + " has the grid " + std::to_string(columns) + " x " + std::to_string(rows) +
                    ", outside 1 to 255 cells";
            return std::nullopt;
        }
        bag.def = sqlite3_column_int64(q.get(), 0);
        bag.def_name = column_text(q.get(), 1);
        bag.columns = static_cast<int32_t>(columns);
        bag.rows = static_cast<int32_t>(rows);
        bag.custom = sqlite3_column_int64(q.get(), 4) != 0;
    }
    Stmt q(db_, kResourceBagCellSql);
    if (!q.ok()) {
        error = "content.db resource bag cell query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_bind_int64(q.get(), 1, bag.def);
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        const int64_t col = sqlite3_column_int64(q.get(), 0), row = sqlite3_column_int64(q.get(), 1), value = sqlite3_column_int64(q.get(), 2);
        if (col < 0 || col > 255 || row < 0 || row > 255 || (value != -1 && value != -2)) {
            error = "content.db resource bag " + std::to_string(item_guid) + " has the cell (" + std::to_string(col) + ", " + std::to_string(row) + ") = " + std::to_string(value);
            return std::nullopt;
        }
        if (bag.matrix.size() <= static_cast<size_t>(col)) bag.matrix.resize(static_cast<size_t>(col) + 1);
        std::vector<int32_t>& column = bag.matrix[static_cast<size_t>(col)];
        if (column.size() <= static_cast<size_t>(row)) column.resize(static_cast<size_t>(row) + 1, -1);
        column[static_cast<size_t>(row)] = static_cast<int32_t>(value);
    }
    if (step != SQLITE_DONE) {
        error = "content.db resource bag cell query failed: " + db_message(db_);
        return std::nullopt;
    }
    return bag;
}

// ---- plan B3 -----------------------------------------------------------------------------------------------------------------
// [C Y B - CoA]

std::optional<StatProgramRow> ContentDb::stat_program(std::string& error) const {
    Stmt q(db_, kStatProgramSql);
    if (!q.ok()) {
        error = "content.db stat program query failed: " + db_message(db_);
        return std::nullopt;
    }
    const int step = sqlite3_step(q.get());
    if (step == SQLITE_DONE) {
        error = "content.db has no stat program";   // the caller adds the way out (PlayerWorld)
        return std::nullopt;
    }
    if (step != SQLITE_ROW) {
        error = "content.db stat program query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_stmt* s = q.get();
    StatProgramRow r;
    // Plan B3 review fix (a): the row's numbers are read as the int64 SQLite holds and compared without narrowing: a crc32 of the
    // real value + 2^32 (or a version, stat or class count beyond an int) used to pass the provenance check through a cast.
    if (!column_is_int(s, 0) || !column_is_text(s, 1) || !column_is_int(s, 2) || !column_is_int(s, 3) || !column_is_int(s, 4)) {
        error = "content.db's stat program row has a column of the wrong storage class (version, stats, classes and crc32 are integers, mode text)";
        return std::nullopt;
    }
    const int64_t version = sqlite3_column_int64(s, 0), stats = sqlite3_column_int64(s, 2), classes = sqlite3_column_int64(s, 3), crc = sqlite3_column_int64(s, 4);
    if (version < 0 || version > INT32_MAX || stats < 0 || stats > INT32_MAX || classes < 0 || classes > INT32_MAX || crc < 0 || crc > 0xFFFFFFFFll) {
        error = "content.db's stat program row has a version, stat count, class count or crc32 outside its range (crc32 " + std::to_string(crc) + ")";
        return std::nullopt;
    }
    r.version = static_cast<int>(version);
    r.mode = column_text(s, 1);
    r.stats = static_cast<int>(stats);
    r.classes = static_cast<int>(classes);
    r.crc32 = static_cast<uint32_t>(crc);
    const void* blob = sqlite3_column_blob(s, 5);
    const int n = sqlite3_column_bytes(s, 5);
    if (!blob || n <= 0) {
        error = "content.db's stat program is empty";
        return std::nullopt;
    }
    r.data.assign(static_cast<const uint8_t*>(blob), static_cast<const uint8_t*>(blob) + n);
    return r;
}

std::optional<stats::ItemGear> ContentDb::item_gear(int64_t guid, std::string& error) const {
    error.clear();
    stats::ItemGear g;
    g.record = guid;
    int64_t block = 0, curve = 0;
    {
        Stmt q(db_, kItemGearSql);
        if (!q.ok()) {
            error = "content.db item gear query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, guid);
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_DONE) return std::nullopt;   // no such item: not an error of the file
        if (step != SQLITE_ROW) {
            error = "content.db item gear query failed: " + db_message(db_);
            return std::nullopt;
        }
        block = sqlite3_column_int64(q.get(), 0);
        curve = sqlite3_column_int64(q.get(), 1);
    }
    read_rarity_bounds(db_, guid, g);   // item rarities, step 0: the rarity an item shows is held inside its RarityMin..RarityMax
    const auto fail = [&](const char* what) {
        error = std::string("content.db ") + what + " query failed for item " + std::to_string(guid) + ": " + db_message(db_);
        return std::nullopt;
    };
    if (curve != 0) {
        Stmt q(db_, kQualityCurveSql);
        if (!q.ok()) return fail("quality curve");
        sqlite3_bind_int64(q.get(), 1, curve);
        int n = 0, step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            if (!column_is_int(q.get(), 0) || sqlite3_column_int64(q.get(), 0) != n || n >= stats::kRarities) {
                error = "content.db's quality curve " + std::to_string(curve) + " has its rarities out of order";
                return std::nullopt;
            }
            if (!column_is_real(q.get(), 1) || !column_is_real(q.get(), 2)) {
                error = "content.db's quality curve " + std::to_string(curve) + " has a band that is not a number";
                return std::nullopt;
            }
            g.bands[static_cast<size_t>(n)] = {sqlite3_column_double(q.get(), 1), sqlite3_column_double(q.get(), 2)};
            ++n;
        }
        if (step != SQLITE_DONE) return fail("quality curve");
        if (n != stats::kRarities) {
            error = "content.db's quality curve " + std::to_string(curve) + " has " + std::to_string(n) + " rarities, not " + std::to_string(stats::kRarities);
            return std::nullopt;
        }
        g.has_curve = true;
    }
    if (block != 0) {
        Stmt q(db_, kStatBlockSql);
        if (!q.ok()) return fail("stat block");
        sqlite3_bind_int64(q.get(), 1, block);
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            stats::BlockStat s;
            if (!column_is_int(q.get(), 0)) {
                error = "content.db's stat block " + std::to_string(block) + " names a stat that is not an integer";
                return std::nullopt;
            }
            s.stat = sqlite3_column_int64(q.get(), 0);
            s.whole = percent_stats_.count(s.stat) == 0;
            for (int r = 0; r < stats::kRarities; ++r) {
                if (!column_is_real(q.get(), 1 + 2 * r) || !column_is_real(q.get(), 2 + 2 * r)) {
                    error = "content.db's stat block " + std::to_string(block) + " has a value of stat " + std::to_string(s.stat) + " that is not a number";
                    return std::nullopt;
                }
                s.min[static_cast<size_t>(r)] = sqlite3_column_double(q.get(), 1 + 2 * r);
                s.max[static_cast<size_t>(r)] = sqlite3_column_double(q.get(), 2 + 2 * r);
            }
            g.stats.push_back(s);
        }
        if (step != SQLITE_DONE) return fail("stat block");
    }
    {
        Stmt q(db_, kItemSetSql);
        if (!q.ok()) return fail("item set");
        sqlite3_bind_int64(q.get(), 1, guid);
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) g.sets.push_back(sqlite3_column_int64(q.get(), 0));
        if (step != SQLITE_DONE) return fail("item set");
    }
    {
        Stmt q(db_, kItemTagSql);
        if (!q.ok()) return fail("item tag");
        sqlite3_bind_int64(q.get(), 1, guid);
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) g.tags.push_back(column_text(q.get(), 0));
        if (step != SQLITE_DONE) return fail("item tag");
    }
    return g;
}
// [C.Y.B :: C O A]

std::optional<stats::SetBonus> ContentDb::set_bonus(int64_t guid, std::string& error) const {
    error.clear();
    Stmt q(db_, kSetBonusSql);
    if (!q.ok()) {
        error = "content.db set bonus query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_bind_int64(q.get(), 1, guid);
    stats::SetBonus out;
    int64_t tier_ord = -1;
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        sqlite3_stmt* s = q.get();
        if (!column_is_int(s, 0) || !column_is_int(s, 1) || !column_is_int(s, 2)) {
            error = "content.db's set " + std::to_string(guid) + " has a tier order, piece count or stat that is not an integer";
            return std::nullopt;
        }
        const int64_t ord = sqlite3_column_int64(s, 0);
        if (ord < 0) {
            error = "content.db's set " + std::to_string(guid) + " has a negative tier order";
            return std::nullopt;   // no bonus rather than a tier from a row that cannot be placed
        }
        if (out.tiers.empty() || ord != tier_ord) {
            // the pieces a tier needs: read as the int64 SQLite holds and range-checked (a set has at most the 83 equipment slots' worth)
            const int64_t pieces = sqlite3_column_int64(s, 1);
            if (pieces < 1 || pieces > 83) {
                error = "content.db's set " + std::to_string(guid) + " has a tier of " + std::to_string(pieces) + " pieces";
                return std::nullopt;
            }
            stats::SetTier t;
            t.pieces = static_cast<int>(pieces);
            out.tiers.push_back(std::move(t));
            tier_ord = ord;
        }
        stats::SetEntry e;
        e.stat = sqlite3_column_int64(s, 2);
        for (int r = 0; r < stats::kRarities; ++r) {
            const int type = sqlite3_column_type(s, 3 + r);
            if (type == SQLITE_NULL) continue;
            if (type != SQLITE_FLOAT && type != SQLITE_INTEGER) {
                error = "content.db's set " + std::to_string(guid) + " has a bonus of stat " + std::to_string(e.stat) + " that is not a number";
                return std::nullopt;
            }
            e.has[static_cast<size_t>(r)] = true;
            e.value[static_cast<size_t>(r)] = sqlite3_column_double(s, 3 + r);
        }
        out.tiers.back().entries.push_back(e);
    }
    if (step != SQLITE_DONE) {
        error = "content.db set bonus query failed: " + db_message(db_);
        return std::nullopt;
    }
    if (out.tiers.empty()) return std::nullopt;   // a set with no bonus rows is no set to the engine
    return out;
}

std::optional<std::map<int, std::string>> ContentDb::equip_slot_names(std::string& error) const {
    Stmt q(db_, kEquipSlotSql);
    if (!q.ok()) {
        error = "content.db equip slot query failed: " + db_message(db_);
        return std::nullopt;
    }
    std::map<int, std::string> out;
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) out[sqlite3_column_int(q.get(), 0)] = column_text(q.get(), 1);
    if (step != SQLITE_DONE) {
        error = "content.db equip slot query failed: " + db_message(db_);
        return std::nullopt;
    }
    return out;
}

// ---- plan D1 -----------------------------------------------------------------------------------------------------------------

namespace {

/// The guids of a one-column query of `parent`, in the query's order; false (error set) when the query fails.
bool guid_list(sqlite3* db, const char* sql, int64_t parent, std::vector<int64_t>& out, std::string& error, const char* what) {
    Stmt q(db, sql);
    if (!q.ok()) {
        error = std::string("content.db ") + what + " query failed: " + db_message(db);
        return false;
    }
    sqlite3_bind_int64(q.get(), 1, parent);
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) out.push_back(sqlite3_column_int64(q.get(), 0));
    if (step != SQLITE_DONE) {
        error = std::string("content.db ") + what + " query failed: " + db_message(db);
        return false;
    }
    return true;
}

}  // namespace

bool ContentDb::item_has_tag(int64_t item_guid, const std::string& tag, std::string& error) const {
    error.clear();
    Stmt q(db_, kItemHasTagSql);
    if (!q.ok()) {
        error = "content.db item tag query failed: " + db_message(db_);
        return false;
    }
    sqlite3_bind_int64(q.get(), 1, item_guid);
    sqlite3_bind_text(q.get(), 2, tag.c_str(), -1, SQLITE_TRANSIENT);
    const int step = sqlite3_step(q.get());
    if (step == SQLITE_ROW) return true;
    if (step != SQLITE_DONE) error = "content.db item tag query failed: " + db_message(db_);
    return false;
}

int64_t ContentDb::consumable_ability(int64_t item_guid, std::string& error) const {
    const auto use = item_use(item_guid, error);
    if (!use || use->activation != "CastAbility" || !use->consume_on_use || use->cast_ability == 0) return 0;
    // The kinds the server runs as an item cast.  One line per tag: a new consumable kind is added here (and to the client's use list) without touching the runtime;
    // the other Item.Consumable.* tags (recipes, enchanting, tempering kits, survey pylons, treasure maps) keep the old answer, a refused use, until they are modelled.
    for (const char* tag : {"Item.Consumable.Food", "Item.Consumable.Drink", "Item.Consumable.Elixir", "Item.Consumable.Potion", "Item.Consumable.Salve",
                            "Item.Consumable.Scroll"}) {
        if (item_has_tag(item_guid, tag, error)) return use->cast_ability;
        if (!error.empty()) return 0;
    }
    return 0;
}

int64_t ContentDb::listed_item_ability(int64_t item_guid, std::string& error) const {
    const int64_t consumable = consumable_ability(item_guid, error);
    if (consumable != 0 || !error.empty()) return consumable;
    // a sport chum: the use casts Economy_SportFishingChum and takes the chum, whatever tags the item carries (none)
    const auto use = item_use(item_guid, error);
    if (use && use->activation == "CastAbility" && use->consume_on_use && use->cast_ability == kAbilitySportFishingChum) return use->cast_ability;
    return 0;
}

int64_t ContentDb::item_box_ability(int64_t item_guid, std::string& error) const {
    error.clear();
    if (!db_ || item_guid <= 0) return 0;
    {
        Stmt check(db_, "SELECT 1 FROM sqlite_master WHERE type='table' AND name='item_box'");
        if (!check.ok()) {
            error = "content.db item_box check failed: " + db_message(db_);
            return 0;
        }
        if (sqlite3_step(check.get()) != SQLITE_ROW) return 0;
    }
    Stmt q(db_, "SELECT 1 FROM item_box WHERE item_guid = ?1");
    if (!q.ok()) {
        error = "content.db item_box query failed: " + db_message(db_);
        return 0;
    }
    sqlite3_bind_int64(q.get(), 1, item_guid);
    const int step = sqlite3_step(q.get());
    if (step == SQLITE_DONE) return 0;
    if (step != SQLITE_ROW) {
        error = "content.db item_box query failed: " + db_message(db_);
        return 0;
    }
    const auto use = item_use(item_guid, error);
    if (!error.empty() || !use || use->activation != "CastAbility" || use->cast_ability == 0) return 0;
    return use->cast_ability;
}

std::optional<ItemUse> ContentDb::item_use(int64_t item_guid, std::string& error) const {
    error.clear();
    ItemUse u;
    {
        Stmt q(db_, kItemUseSql);
        if (!q.ok()) {
            error = "content.db item use query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, item_guid);
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_DONE) return std::nullopt;   // an item that is not used
        if (step != SQLITE_ROW) {
            error = "content.db item use query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_stmt* s = q.get();
        if (!column_is_text(s, 1) || !column_is_int(s, 2) || !column_is_real(s, 3) || !column_is_int(s, 4) || !column_is_int(s, 5)) {
            error = "content.db item_use " + std::to_string(item_guid) + " has a column of the wrong storage class";
            return std::nullopt;
        }
        u.item = sqlite3_column_int64(s, 0);
        u.activation = column_text(s, 1);
        u.consume_on_use = sqlite3_column_int64(s, 2) != 0;
        u.cooldown = sqlite3_column_double(s, 3);
        u.disabled_in_combat = sqlite3_column_int64(s, 4) != 0;
        u.cast_ability = sqlite3_column_int64(s, 5);
    }
    if (!guid_list(db_, kItemActionSql, item_guid, u.actions, error, "item action")) return std::nullopt;
    return u;
}
// -- CoA . C-Y-B --

std::optional<std::vector<ItemLearnRow>> ContentDb::item_learn(int64_t item_guid, std::string& error) const {
    error.clear();
    {
        // the table is contentc version 44's: a file without it is an older one (no recipe item is learned, as before)
        Stmt q(db_, kItemLearnTableSql);
        if (!q.ok()) {
            error = "content.db item_learn query failed: " + db_message(db_);
            return std::nullopt;
        }
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_DONE) return std::nullopt;
        if (step != SQLITE_ROW) {
            error = "content.db item_learn query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    std::vector<ItemLearnRow> out;
    Stmt q(db_, kItemLearnSql);
    if (!q.ok()) {
        error = "content.db item_learn query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_bind_int64(q.get(), 1, item_guid);
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        sqlite3_stmt* s = q.get();
        if (!column_is_int(s, 0) || !column_is_int(s, 1) || !column_is_int(s, 2)) {
            error = "content.db item_learn of item " + std::to_string(item_guid) + " has a column of the wrong storage class";
            return std::nullopt;
        }
        ItemLearnRow r;
        r.recipe = sqlite3_column_int64(s, 0);
        r.profession = sqlite3_column_int64(s, 1);
        r.certification = sqlite3_column_int64(s, 2);
        if (r.recipe == 0) {
            error = "content.db item_learn of item " + std::to_string(item_guid) + " names no recipe";
            return std::nullopt;
        }
        out.push_back(r);
    }
    if (step != SQLITE_DONE) {
        error = "content.db item_learn query failed: " + db_message(db_);
        return std::nullopt;
    }
    return out;
}

std::optional<ActionResponse> ContentDb::action_response(int64_t guid, std::string& error) const {
    error.clear();
    ActionResponse a;
    {
        Stmt q(db_, kActionSql);
        if (!q.ok()) {
            error = "content.db action response query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, guid);
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_DONE) return std::nullopt;
        if (step != SQLITE_ROW) {
            error = "content.db action response query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_stmt* s = q.get();
        if (!column_is_text(s, 1) || !column_is_text(s, 2) || !column_is_int(s, 3) || !column_is_int(s, 5)) {
            error = "content.db action_response " + std::to_string(guid) + " has a column of the wrong storage class";
            return std::nullopt;
        }
        a.guid = sqlite3_column_int64(s, 0);
        a.name = column_text(s, 1);
        a.response_type = column_text(s, 2);
        a.class_guid = sqlite3_column_int64(s, 3);
        a.class_name = column_text(s, 4);
        a.remove_up_to_quantity = sqlite3_column_int64(s, 5) != 0;
    }
    if (!guid_list(db_, kActionRewardSql, guid, a.reward_tables, error, "action reward")) return std::nullopt;
    return a;
}

std::optional<RewardTable> ContentDb::reward_table(int64_t guid, std::string& error) const {
    error.clear();
    RewardTable t;
    {
        Stmt q(db_, kRewardTableSql);
        if (!q.ok()) {
            error = "content.db reward table query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, guid);
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_DONE) return std::nullopt;
        if (step != SQLITE_ROW) {
            error = "content.db reward table query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_stmt* s = q.get();
        if (!column_is_text(s, 1) || !column_is_text(s, 2) || !column_is_int(s, 3) || !column_is_int(s, 4)) {
            error = "content.db reward_table " + std::to_string(guid) + " has a column of the wrong storage class";
            return std::nullopt;
        }
        const int64_t below = sqlite3_column_int64(s, 3);
        if (below < -1 || below > 255) {
            error = "content.db reward_table " + std::to_string(guid) + " has level_below " + std::to_string(below);
            return std::nullopt;
        }
        t.guid = sqlite3_column_int64(s, 0);
        t.name = column_text(s, 1);
        t.predicate = column_text(s, 2);
        t.level_below = static_cast<int>(below);
        t.modelled = sqlite3_column_int64(s, 4) != 0;
    }
    {
        Stmt q(db_, kRewardItemSql);
        if (!q.ok()) {
            error = "content.db reward item query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, guid);
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1) || !column_is_int(s, 2)) {
                error = "content.db reward_item of table " + std::to_string(guid) + " has a column of the wrong storage class";
                return std::nullopt;
            }
            const int64_t quantity = sqlite3_column_int64(s, 2);
            if (quantity < 1 || quantity > 1000000) {
                error = "content.db reward_item of table " + std::to_string(guid) + " grants " + std::to_string(quantity) + " of an item";
                return std::nullopt;
            }
            t.items.push_back({sqlite3_column_int64(s, 0), sqlite3_column_int64(s, 1), static_cast<int32_t>(quantity)});
        }
        if (step != SQLITE_DONE) {
            error = "content.db reward item query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    {
        Stmt q(db_, kRewardXpSql);
        if (!q.ok()) {
            error = "content.db reward xp query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, guid);
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_text(s, 0) || !column_is_int(s, 1) || !column_is_real(s, 2) || !column_is_int(s, 3) || !column_is_int(s, 4) || !column_is_int(s, 5) ||
                !column_is_text(s, 6)) {
                error = "content.db reward_xp of table " + std::to_string(guid) + " has a column of the wrong storage class";
                return std::nullopt;
            }
            const int64_t target = sqlite3_column_int64(s, 1);
            if (target < 0 || target > 255) {
                error = "content.db reward_xp of table " + std::to_string(guid) + " has target_level " + std::to_string(target);
                return std::nullopt;
            }
            RewardXp x;
            x.experience_type = column_text(s, 0);
            x.target_level = static_cast<int>(target);
            x.margin = sqlite3_column_double(s, 2);
            x.curve_guid = sqlite3_column_int64(s, 3);
            x.mult_stat_guid = sqlite3_column_int64(s, 4);
            x.expr = sqlite3_column_int64(s, 5);
            x.expression = column_text(s, 6);
            t.experience.push_back(std::move(x));
        }
        if (step != SQLITE_DONE) {
            error = "content.db reward xp query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    return t;
}
// (CoA | C-Y-B)

std::optional<int32_t> ContentDb::variation_quality(int64_t variation, std::string& error) const {
    error.clear();
    if (variation == 0) return std::nullopt;
    Stmt q(db_, kVariationQualitySql);
    if (!q.ok()) return std::nullopt;   // a file without the variation tables (older than contentc 13) reads none
    sqlite3_bind_int64(q.get(), 1, variation);
    const int step = sqlite3_step(q.get());
    if (step == SQLITE_DONE) return std::nullopt;   // no such variation, or one with no formula
    if (step != SQLITE_ROW) {
        error = "content.db item_variation query failed: " + db_message(db_);
        return std::nullopt;
    }
    // the formula is one whole number ("71") or it is more than that (a roll): only the number is read here
    std::string text = column_text(q.get(), 0);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    size_t from = 0;
    while (from < text.size() && std::isspace(static_cast<unsigned char>(text[from]))) ++from;
    text.erase(0, from);
    if (text.empty() || text.size() > 3 || !std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) return std::nullopt;
    const int value = std::atoi(text.c_str());
    if (value < items::kMinQuality || value > items::kMaxQuality) return std::nullopt;
    return static_cast<int32_t>(value);
}

std::optional<LevelingType> ContentDb::leveling_type_named(const std::string& name, std::string& error) const {
    LevelingType t;
    {
        Stmt q(db_, kLevelingTypeSql);
        if (!q.ok()) {
            error = "content.db leveling type query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_bind_text(q.get(), 1, name.c_str(), static_cast<int>(name.size()), SQLITE_TRANSIENT);
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_DONE) {
            error = "content.db has no leveling type named '" + name + "'";
            return std::nullopt;
        }
        if (step != SQLITE_ROW) {
            error = "content.db leveling type query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_stmt* s = q.get();
        if (!column_is_int(s, 0) || !column_is_text(s, 1) || !column_is_text(s, 2) || !column_is_int(s, 3) || !column_is_int(s, 4) || !column_is_int(s, 5)) {
            error = "content.db leveling_type '" + name + "' has a column of the wrong storage class";
            return std::nullopt;
        }
        const int64_t cap = sqlite3_column_int64(s, 3);
        if (cap < 0 || cap > 255) {
            error = "content.db leveling_type '" + name + "' has level_cap " + std::to_string(cap);
            return std::nullopt;
        }
        t.guid = sqlite3_column_int64(s, 0);
        t.name = column_text(s, 1);
        t.experience_type = column_text(s, 2);
        t.level_cap = static_cast<int>(cap);
        t.uses_debt = sqlite3_column_int64(s, 4) != 0;
        t.xp_mult_stat_guid = sqlite3_column_int64(s, 5);
    }
    Stmt q(db_, kLevelingCurveSql);
    if (!q.ok()) {
        error = "content.db leveling curve query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_bind_int64(q.get(), 1, t.guid);
    int step;
    int64_t last_level = 0, last_xp = -1;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        sqlite3_stmt* s = q.get();
        if (!column_is_int(s, 0) || !column_is_int(s, 1)) {
            error = "content.db leveling_curve of '" + name + "' has a key that is not a whole level at a whole XP total";
            return std::nullopt;
        }
        const int64_t level = sqlite3_column_int64(s, 0), xp = sqlite3_column_int64(s, 1);
        if (level < 1 || level > 255 || level <= last_level || xp < 0 || xp < last_xp) {
            error = "content.db leveling_curve of '" + name + "' is not ascending whole levels from 1 at non-decreasing XP (level " + std::to_string(level) +
                    " at " + std::to_string(xp) + ")";
            return std::nullopt;
        }
        last_level = level;
        last_xp = xp;
        t.curve.emplace_back(static_cast<int>(level), xp);
    }
    if (step != SQLITE_DONE) {
        error = "content.db leveling curve query failed: " + db_message(db_);
        return std::nullopt;
    }
    if (t.curve.empty() || t.curve.front().first != 1) {
        error = "content.db leveling_curve of '" + name + "' does not start at level 1";
        return std::nullopt;
    }
    return t;
}

std::vector<std::string> ContentDb::leveling_type_names(const std::string& experience_type, const std::string& prefix, std::string& error) const {
    error.clear();
    std::vector<std::string> out;
    Stmt q(db_, kLevelingNamesSql);
    if (!q.ok()) {
        error = "content.db leveling type query failed: " + db_message(db_);
        return out;
    }
    sqlite3_bind_text(q.get(), 1, experience_type.c_str(), static_cast<int>(experience_type.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(q.get(), 2, prefix.c_str(), static_cast<int>(prefix.size()), SQLITE_TRANSIENT);
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        if (!column_is_text(q.get(), 0)) {
            error = "content.db leveling_type has a name that is not text";
            return {};
        }
        out.push_back(column_text(q.get(), 0));
    }
    if (step != SQLITE_DONE) {
        error = "content.db leveling type query failed: " + db_message(db_);
        return {};
    }
    return out;
}

std::optional<CurveRow> ContentDb::stat_curve(int64_t guid, std::string& error) const {
    error.clear();
    Stmt q(db_, kStatCurveSql);
    if (!q.ok()) {
        error = "content.db stat curve query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_bind_int64(q.get(), 1, guid);
    CurveRow out;
    out.guid = guid;
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        sqlite3_stmt* s = q.get();
        if (!column_is_text(s, 0) || !column_is_real(s, 1) || !column_is_real(s, 2) || !column_is_text(s, 3)) {
            error = "content.db stat_curve " + std::to_string(guid) + " has a column of the wrong storage class";
            return std::nullopt;
        }
        out.name = column_text(s, 0);
        CurveKeyRow k;
        k.level = sqlite3_column_double(s, 1);
        k.value = sqlite3_column_double(s, 2);
        k.interp = column_text(s, 3);
        out.keys.push_back(std::move(k));
    }
    if (step != SQLITE_DONE) {
        error = "content.db stat curve query failed: " + db_message(db_);
        return std::nullopt;
    }
    if (out.keys.empty()) return std::nullopt;
    return out;
}
// [CoA - C | Y | B]

std::optional<FoliageData> ContentDb::foliage_data(std::string& error) const {
    error.clear();
    {
        Stmt q(db_, kFoliageTableSql);
        if (!q.ok()) {
            error = "content.db table query failed: " + db_message(db_);
            return std::nullopt;
        }
        int found = 0, step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) ++found;
        if (step != SQLITE_DONE) {
            error = "content.db table query failed: " + db_message(db_);
            return std::nullopt;
        }
        if (found == 0) return std::nullopt;
        if (found != 4) {
            error = "content.db has some of the foliage tables (foliage_def, foliage_state, gather_interaction, gather_interaction_def) and not all: rebuild it with this checkout's contentc";
            return std::nullopt;
        }
    }
    FoliageData out;
    const auto bad = [&](const char* table, const std::string& what) {
        error = std::string("content.db ") + table + ": " + what;
        return std::optional<FoliageData>{};
    };
    // each query: the columns' storage classes are checked (a column of another class is not what contentc writes), then the row is read by `read`
    const auto each = [&](const char* sql, const char* table, const std::vector<char>& kinds, const auto& read) -> bool {
        Stmt q(db_, sql);
        if (!q.ok()) {
            error = std::string("content.db ") + table + " query failed: " + db_message(db_);
            return false;
        }
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (size_t c = 0; c < kinds.size(); ++c) {
                const int col = static_cast<int>(c);
                const bool ok = kinds[c] == 'i' ? column_is_int(s, col) : kinds[c] == 'r' ? column_is_real(s, col) : column_is_text(s, col);
                if (!ok) {
                    error = std::string("content.db ") + table + " has a column of the wrong storage class";
                    return false;
                }
            }
            if (!read(s)) return false;
        }
        if (step != SQLITE_DONE) {
            error = std::string("content.db ") + table + " query failed: " + db_message(db_);
            return false;
        }
        return true;
    };
    const auto state_ok = [](int64_t v) { return v >= kFoliageInfancy && v <= kFoliageEmpty; };
    if (!each(kFoliageDefSql, "foliage_def", {'i', 't', 'r', 'i', 'i', 'i', 'i', 'i', 'i', 'i', 'i'}, [&](sqlite3_stmt* s) {
            FoliageDefRow r;
            r.guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.empty_duration = sqlite3_column_double(s, 2);
            r.dynamic_guid = sqlite3_column_int64(s, 3);
            const int64_t paint = sqlite3_column_int64(s, 4), gatherable = sqlite3_column_int64(s, 5), lo = sqlite3_column_int64(s, 6), hi = sqlite3_column_int64(s, 7);
            if (!state_ok(paint) || !state_ok(gatherable) || !state_ok(lo) || !state_ok(hi) || !(r.empty_duration >= 0)) {
                error = "content.db foliage_def " + r.name + " has a state outside Infancy..Empty or a negative empty duration";
                return false;
            }
            r.paint_state = static_cast<int>(paint);
            r.gatherable_state = static_cast<int>(gatherable);
            r.min_state = static_cast<int>(lo);
            r.max_state = static_cast<int>(hi);
            for (int i = 0; i < 3; ++i) r.state_guids[i] = sqlite3_column_int64(s, 8 + i);
            out.defs_by_name.emplace(r.name, r.guid);
            out.defs[r.guid] = std::move(r);
            return true;
        })) {
        return std::nullopt;
    }
    if (!each(kFoliageStateSql, "foliage_state", {'i', 't', 'r', 'i', 'r', 'r', 'r'}, [&](sqlite3_stmt* s) {
            FoliageStateRow r;
            r.guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.lifecycle_duration = sqlite3_column_double(s, 2);
            r.interaction_guid = sqlite3_column_int64(s, 3);
            r.override_distance = sqlite3_column_double(s, 4);
            r.override_angle = sqlite3_column_double(s, 5);
            r.collision_radius = sqlite3_column_double(s, 6);
            if (!(r.lifecycle_duration >= 0) || !(r.collision_radius >= 0)) {
                error = "content.db foliage_state " + r.name + " has a negative lifecycle duration or collision radius";
                return false;
            }
            out.states[r.guid] = std::move(r);
            return true;
        })) {
        return std::nullopt;
    }
    if (!each(kGatherInteractionSql, "gather_interaction", {'i', 't', 'i', 'i', 'i', 'i', 'i', 'r', 'i', 'i', 'i', 'i', 'r', 'r', 'i'}, [&](sqlite3_stmt* s) {
            GatherInteractionRow r;
            r.guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            const int64_t target = sqlite3_column_int64(s, 2), tier = sqlite3_column_int64(s, 5), slot = sqlite3_column_int64(s, 6);
            if (!state_ok(target) || tier < 0 || tier > 4 || slot < -1 || slot > 255) {
                error = "content.db gather_interaction " + r.name + " has target state " + std::to_string(target) + ", certification tier " + std::to_string(tier) + " and tool slot " +
                        std::to_string(slot);
                return false;
            }
            r.target_state = static_cast<int>(target);
            r.profession_guid = sqlite3_column_int64(s, 3);
            r.cert_guid = sqlite3_column_int64(s, 4);
            r.cert_tier = static_cast<int>(tier);
            r.tool_slot = static_cast<int>(slot);
            r.base_duration = sqlite3_column_double(s, 7);
            r.duration_expr = sqlite3_column_int64(s, 8);
            r.durability_expr = sqlite3_column_int64(s, 9);
            r.reward_guid = sqlite3_column_int64(s, 10);
            r.interaction_guid = sqlite3_column_int64(s, 11);
            r.interact_radius = sqlite3_column_double(s, 12);
            r.interact_tolerance = sqlite3_column_double(s, 13);
            r.allow_in_combat = sqlite3_column_int64(s, 14) != 0;
            if (!(r.base_duration >= 0) || !(r.interact_radius >= 0) || !(r.interact_tolerance >= 0)) {
                error = "content.db gather_interaction " + r.name + " has a negative or no-number duration or range";
                return false;
            }
            out.interactions[r.guid] = std::move(r);
            return true;
        })) {
        return std::nullopt;
    }
    if (!each(kGatherInteractionDefSql, "gather_interaction_def", {'i', 't', 'i', 'r', 'r', 'r', 'i'}, [&](sqlite3_stmt* s) {
            GatherInteractionDefRow r;
            r.guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.gather_guid = sqlite3_column_int64(s, 2);
            r.interact_radius = sqlite3_column_double(s, 3);
            r.interact_tolerance = sqlite3_column_double(s, 4);
            r.discovery_distance = sqlite3_column_double(s, 5);
            r.allow_in_combat = sqlite3_column_int64(s, 6) != 0;
            out.interaction_defs[r.guid] = std::move(r);
            return true;
        })) {
        return std::nullopt;
    }
    if (out.defs.empty() || out.states.empty() || out.interactions.empty()) return bad("foliage tables", "a table is empty");
    return out;
}
// -- C.O.A . C_Y_B --

std::optional<GatherData> ContentDb::gather_data(std::string& error) const {
    error.clear();
    {
        // a file without the tables is an older one (the tests' small fixtures): no gathering, and no error
        Stmt q(db_, kGatherTableSql);
        if (!q.ok()) {
            error = "content.db table query failed: " + db_message(db_);
            return std::nullopt;
        }
        int found = 0, step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) ++found;
        if (step != SQLITE_DONE) {
            error = "content.db table query failed: " + db_message(db_);
            return std::nullopt;
        }
        if (found == 0) return std::nullopt;
        if (found != 3) {
            error = "content.db has some of the gathering tables (gather_def, gather_tool, item_variation) and not all: rebuild it with this checkout's contentc";
            return std::nullopt;
        }
    }
    GatherData out;
    const auto wrong = [&](const char* table) {
        error = std::string("content.db ") + table + " has a column of the wrong storage class";
        return std::optional<GatherData>{};
    };
    {
        Stmt q(db_, kGatherDefSql);
        if (!q.ok()) {
            error = "content.db gather_def query failed: " + db_message(db_);
            return std::nullopt;
        }
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (const int c : {0, 4, 7, 8, 9, 10, 11, 13, 14, 15}) {
                if (!column_is_int(s, c)) return wrong("gather_def");
            }
            if (!column_is_text(s, 1)) return wrong("gather_def");
            for (const int c : {2, 3, 5, 6, 12}) {
                if (!column_is_real(s, c)) return wrong("gather_def");
            }
            GatherDefRow r;
            r.guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.empty_duration = sqlite3_column_double(s, 2);
            r.override_respawn = sqlite3_column_double(s, 3);
            r.interaction_guid = sqlite3_column_int64(s, 4);
            r.interact_radius = sqlite3_column_double(s, 5);
            r.interact_tolerance = sqlite3_column_double(s, 6);
            r.allow_in_combat = sqlite3_column_int64(s, 7) != 0;
            r.profession_guid = sqlite3_column_int64(s, 8);
            const int64_t slot = sqlite3_column_int64(s, 9), tier = sqlite3_column_int64(s, 11);
            if (slot < 0 || slot > 255 || tier < 0 || tier > 4) {
                error = "content.db gather_def " + r.name + " has tool slot " + std::to_string(slot) + " and certification tier " + std::to_string(tier);
                return std::nullopt;
            }
            r.tool_slot = static_cast<int>(slot);
            r.cert_guid = sqlite3_column_int64(s, 10);
            r.cert_tier = static_cast<int>(tier);
            r.base_duration = sqlite3_column_double(s, 12);
            r.duration_expr = sqlite3_column_int64(s, 13);
            r.durability_expr = sqlite3_column_int64(s, 14);
            r.reward_guid = sqlite3_column_int64(s, 15);
            if (!(r.interact_radius >= 0) || !(r.interact_tolerance >= 0) || !(r.base_duration >= 0) || !(r.empty_duration >= 0) || !(r.override_respawn >= 0)) {
                error = "content.db gather_def " + r.name + " has a negative or no-number range, duration or respawn";
                return std::nullopt;
            }
            out.defs[r.guid] = std::move(r);
        }
        if (step != SQLITE_DONE) {
            error = "content.db gather_def query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    {
        Stmt q(db_, kGatherToolSql);
        if (!q.ok()) {
            error = "content.db gather_tool query failed: " + db_message(db_);
            return std::nullopt;
        }
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (const int c : {0, 2, 3, 4, 5, 6, 7}) {
                if (!column_is_int(s, c)) return wrong("gather_tool");
            }
            if (!column_is_text(s, 1)) return wrong("gather_tool");
            const int64_t tier = sqlite3_column_int64(s, 4), slot = sqlite3_column_int64(s, 5);
            if (tier < 0 || tier > 4 || slot < 0 || slot > 255) {
                error = "content.db gather_tool " + column_text(s, 1) + " has certification tier " + std::to_string(tier) + " and slot " + std::to_string(slot);
                return std::nullopt;
            }
            GatherToolRow r;
            r.item_guid = sqlite3_column_int64(s, 0);
            r.item_name = column_text(s, 1);
            r.profession_guid = sqlite3_column_int64(s, 2);
            r.cert_guid = sqlite3_column_int64(s, 3);
            r.cert_tier = static_cast<int>(tier);
            r.tool_slot = static_cast<int>(slot);
            r.required_profession = sqlite3_column_int64(s, 6);
            r.required_cert = sqlite3_column_int64(s, 7);
            out.tools[r.item_guid] = std::move(r);
        }
        if (step != SQLITE_DONE) {
            error = "content.db gather_tool query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    {
        Stmt q(db_, kItemVariationSql);
        if (!q.ok()) {
            error = "content.db item_variation query failed: " + db_message(db_);
            return std::nullopt;
        }
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (const int c : {0, 1, 2}) {
                if (!column_is_int(s, c)) return wrong("item_variation");
            }
            const int64_t guid = sqlite3_column_int64(s, 0);
            out.quality_expr[guid] = sqlite3_column_int64(s, 1);
            out.durability_expr[guid] = sqlite3_column_int64(s, 2);
        }
        if (step != SQLITE_DONE) {
            error = "content.db item_variation query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    return out;
}
// ~ Cyb - C O A ~

std::optional<CurrencyData> ContentDb::currency_data(std::string& error) const {
    error.clear();
    {
        Stmt q(db_, kCurrencyTableSql);
        if (!q.ok()) {
            error = "content.db table query failed: " + db_message(db_);
            return std::nullopt;
        }
        int found = 0, step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) ++found;
        if (step != SQLITE_DONE) {
            error = "content.db table query failed: " + db_message(db_);
            return std::nullopt;
        }
        if (found == 0) return std::nullopt;
        if (found != 2) {
            error = "content.db has one of the currency tables (currency_tier, currency_def) and not both: rebuild it with this checkout's contentc";
            return std::nullopt;
        }
    }
    CurrencyData out;
    const auto wrong = [&](const char* table) {
        error = std::string("content.db ") + table + " has a column of the wrong storage class";
        return std::optional<CurrencyData>{};
    };
    {
        Stmt q(db_, kCurrencyTierSql);
        if (!q.ok()) {
            error = "content.db currency_tier query failed: " + db_message(db_);
            return std::nullopt;
        }
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_text(s, 1) || !column_is_int(s, 2)) return wrong("currency_tier");
            CurrencyTierRow r;
            r.guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.max_base_quantity = sqlite3_column_int64(s, 2);
            out.tiers.push_back(std::move(r));
        }
        if (step != SQLITE_DONE) {
            error = "content.db currency_tier query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    {
        Stmt q(db_, kCurrencyDefSql);
        if (!q.ok()) {
            error = "content.db currency_def query failed: " + db_message(db_);
            return std::nullopt;
        }
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (const int c : {0, 2, 3, 4, 5}) {
                if (!column_is_int(s, c)) return wrong("currency_def");
            }
            if (!column_is_text(s, 1)) return wrong("currency_def");
            const int64_t ord = sqlite3_column_int64(s, 3);
            if (ord < 0 || ord > 255) {
                error = "content.db currency_def " + column_text(s, 1) + " has the place " + std::to_string(ord) + " in its tier";
                return std::nullopt;
            }
            CurrencyDefRow r;
            r.guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.tier = sqlite3_column_int64(s, 2);
            r.ord = static_cast<int>(ord);
            r.item = sqlite3_column_int64(s, 4);
            r.rate = sqlite3_column_int64(s, 5);
            out.defs.push_back(std::move(r));
        }
        if (step != SQLITE_DONE) {
            error = "content.db currency_def query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    return out;
}

std::optional<ProfessionData> ContentDb::profession_data(std::string& error) const {
    error.clear();
    {
        // a file without the tables is an older one (the tests' small fixtures): no professions, and no error
        Stmt q(db_, kProfessionTableSql);
        if (!q.ok()) {
            error = "content.db table query failed: " + db_message(db_);
            return std::nullopt;
        }
        int found = 0, step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) ++found;
        if (step != SQLITE_DONE) {
            error = "content.db table query failed: " + db_message(db_);
            return std::nullopt;
        }
        if (found == 0) return std::nullopt;
        if (found != 3) {
            error = "content.db has some of the profession tables (profession, certification_level, action_certification) and not all: rebuild it with this checkout's contentc";
            return std::nullopt;
        }
    }
    ProfessionData out;
    const auto wrong = [&](const char* table) {
        error = std::string("content.db ") + table + " has a column of the wrong storage class";
        return std::optional<ProfessionData>{};
    };
    std::vector<std::string> leveling_names;
    {
        Stmt q(db_, kProfessionSql);
        if (!q.ok()) {
            error = "content.db profession query failed: " + db_message(db_);
            return std::nullopt;
        }
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_text(s, 1) || !column_is_text(s, 2) || !column_is_int(s, 3) || !column_is_int(s, 4)) return wrong("profession");
            ProfessionRow r;
            r.guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.category = column_text(s, 2);
            r.leveling_type_guid = sqlite3_column_int64(s, 3);
            r.skill_tree_guid = sqlite3_column_int64(s, 4);
            if (!column_is_text(s, 5)) {
                error = "content.db profession " + r.name + " names the leveling type " + std::to_string(r.leveling_type_guid) + ", which content.db does not have";
                return std::nullopt;
            }
            leveling_names.push_back(column_text(s, 5));
            out.professions.push_back(std::move(r));
        }
        if (step != SQLITE_DONE) {
            error = "content.db profession query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    for (size_t i = 0; i < out.professions.size(); ++i) {
        std::string why;
        auto type = leveling_type_named(leveling_names[i], why);
        if (!type) {
            error = "the leveling type of profession " + out.professions[i].name + ": " + why;
            return std::nullopt;
        }
        out.professions[i].leveling = std::move(*type);
    }
    {
        Stmt q(db_, kCertificationSql);
        if (!q.ok()) {
            error = "content.db certification level query failed: " + db_message(db_);
            return std::nullopt;
        }
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (const int c : {0, 2, 3, 4, 5, 6}) {
                if (!column_is_int(s, c)) return wrong("certification_level");
            }
            if (!column_is_text(s, 1)) return wrong("certification_level");
            const int64_t tier = sqlite3_column_int64(s, 2), lo = sqlite3_column_int64(s, 3), hi = sqlite3_column_int64(s, 4), allow = sqlite3_column_int64(s, 6);
            if (tier < 0 || tier > 255 || lo < 1 || lo > 255 || hi < lo || hi > 255 || allow < 0 || allow > 1000) {
                error = "content.db certification_level " + column_text(s, 1) + " has tier " + std::to_string(tier) + ", levels " + std::to_string(lo) + " to " +
                        std::to_string(hi) + " and a limit of " + std::to_string(allow);
                return std::nullopt;
            }
            CertificationRow r;
            r.guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.tier = static_cast<int>(tier);
            r.min_level = static_cast<int>(lo);
            r.max_level = static_cast<int>(hi);
            r.limited = sqlite3_column_int64(s, 5) != 0;
            r.max_allowable = static_cast<int>(allow);
            out.certifications.push_back(std::move(r));
        }
        if (step != SQLITE_DONE) {
            error = "content.db certification level query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    {
        Stmt q(db_, kCertificationActionSql);
        if (!q.ok()) {
            error = "content.db certification action query failed: " + db_message(db_);
            return std::nullopt;
        }
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_text(s, 1) || !column_is_int(s, 2) || !column_is_text(s, 3)) return wrong("action_certification");
            CertificationActionRow r;
            r.action_guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.profession_guid = sqlite3_column_int64(s, 2);
            const std::string what = column_text(s, 3);
            if (what != "Promote" && what != "Demote") {
                error = "content.db action_certification " + r.name + " is a '" + what + "' (Promote or Demote)";
                return std::nullopt;
            }
            r.promote = what == "Promote";
            out.actions[r.action_guid] = std::move(r);
        }
        if (step != SQLITE_DONE) {
            error = "content.db certification action query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    return out;
}
// -- C.O.A & Cyb --

std::optional<std::vector<AutoGrant>> ContentDb::auto_grants(int64_t leveling_type_guid, std::string& error) const {
    std::vector<AutoGrant> out;
    {
        Stmt q(db_, kAutoGrantSql);
        if (!q.ok()) {
            error = "content.db auto grant query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, leveling_type_guid);
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (const int col : {0, 2, 3, 5, 6, 8, 9}) {
                if (!column_is_int(s, col)) {
                    error = "content.db skill_auto_grant has a column of the wrong storage class";
                    return std::nullopt;
                }
            }
            const int64_t level = sqlite3_column_int64(s, 5);
            if (level < 1 || level > 255) {
                error = "content.db skill_auto_grant has level_requirement " + std::to_string(level);
                return std::nullopt;
            }
            AutoGrant g;
            g.tree_guid = sqlite3_column_int64(s, 0);
            g.tree_name = column_text(s, 1);
            g.leveling_type_guid = sqlite3_column_int64(s, 2);
            g.node_guid = sqlite3_column_int64(s, 3);
            g.node_name = column_text(s, 4);
            g.level_requirement = static_cast<int>(level);
            g.skill_guid = sqlite3_column_int64(s, 6);
            g.skill_name = column_text(s, 7);
            g.rank_guid = sqlite3_column_int64(s, 8);
            g.effect_guid = sqlite3_column_int64(s, 9);
            out.push_back(std::move(g));
        }
        if (step != SQLITE_DONE) {
            error = "content.db auto grant query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    for (AutoGrant& g : out) {
        if (g.rank_guid == 0) continue;
        Stmt q(db_, kRankModSql);
        if (!q.ok()) {
            error = "content.db rank mod query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, g.rank_guid);
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_real(s, 2)) {
                error = "content.db skill_rank_stat_mod of rank " + std::to_string(g.rank_guid) + " has a column of the wrong storage class";
                return std::nullopt;
            }
            g.mods.push_back({sqlite3_column_int64(s, 0), column_text(s, 1), sqlite3_column_double(s, 2)});
        }
        if (step != SQLITE_DONE) {
            error = "content.db rank mod query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    return out;
}
// ~ C Y B - C | O | A ~

std::optional<TalentData> ContentDb::talent_data(std::string& error) const {
    TalentData out;
    const auto bad = [&](const char* table) {
        error = std::string("content.db ") + table + " has a column of the wrong storage class";
        return std::nullopt;
    };
    const auto failed = [&](const char* what) {
        error = std::string("content.db ") + what + " query failed: " + db_message(db_);
        return std::nullopt;
    };
    // the point types
    {
        Stmt q(db_, kPointTypeSql);
        if (!q.ok()) return failed("skill_point_type");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            if (!column_is_int(q.get(), 0) || !column_is_text(q.get(), 1)) return bad("skill_point_type");
            out.point_types[column_text(q.get(), 1)] = sqlite3_column_int64(q.get(), 0);
        }
        if (step != SQLITE_DONE) return failed("skill_point_type");
    }
    {
        Stmt q(db_, kLevelingPointSql);
        if (!q.ok()) return failed("leveling_point");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (const int col : {0, 1, 2, 3}) {
                if (!column_is_int(s, col)) return bad("leveling_point");
            }
            const int64_t level = sqlite3_column_int64(s, 1), qty = sqlite3_column_int64(s, 3);
            if (level < 1 || level > 255 || qty < 0 || qty > 1000) {
                error = "content.db leveling_point has a level or quantity out of range";
                return std::nullopt;
            }
            out.points[sqlite3_column_int64(s, 0)][static_cast<int>(level)][sqlite3_column_int64(s, 2)] = qty;
        }
        if (step != SQLITE_DONE) return failed("leveling_point");
    }
    // the ranks by skill, with their costs and mods
    std::map<int64_t, std::vector<SkillCost>> costs;
    {
        Stmt q(db_, kRankCostSql);
        if (!q.ok()) return failed("skill_rank_cost");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (const int col : {0, 1, 2, 3}) {
                if (!column_is_int(s, col)) return bad("skill_rank_cost");
            }
            const int64_t qty = sqlite3_column_int64(s, 3);
            if (qty < 1 || qty > 1000) {
                error = "content.db skill_rank_cost has a quantity out of range";
                return std::nullopt;
            }
            costs[sqlite3_column_int64(s, 0)].push_back({sqlite3_column_int64(s, 2), qty});
        }
        if (step != SQLITE_DONE) return failed("skill_rank_cost");
    }
    std::map<int64_t, std::vector<RankStatMod>> mods;
    {
        Stmt q(db_, kAllRankModSql);
        if (!q.ok()) return failed("skill_rank_stat_mod");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1) || !column_is_real(s, 3)) return bad("skill_rank_stat_mod");
            mods[sqlite3_column_int64(s, 0)].push_back({sqlite3_column_int64(s, 1), column_text(s, 2), sqlite3_column_double(s, 3)});
        }
        if (step != SQLITE_DONE) return failed("skill_rank_stat_mod");
    }
    std::map<int64_t, std::vector<SkillRankRow>> ranks_of_skill;
    {
        Stmt q(db_, kSkillRankSql);
        if (!q.ok()) return failed("skill_rank");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (const int col : {0, 1, 2, 4, 6, 8}) {
                if (!column_is_int(s, col)) return bad("skill_rank");
            }
            if (!column_is_real(s, 9)) return bad("skill_rank");
            SkillRankRow r;
            r.ord = static_cast<int>(sqlite3_column_int64(s, 1));
            r.guid = sqlite3_column_int64(s, 2);
            r.name = column_text(s, 3);
            r.ability = sqlite3_column_int64(s, 4);
            r.ability_name = column_text(s, 5);
            r.effect = sqlite3_column_int64(s, 6);
            r.effect_name = column_text(s, 7);
            r.effect_infinite = sqlite3_column_int64(s, 8) != 0;
            r.effect_duration = sqlite3_column_double(s, 9);
            if (!(r.effect_duration >= 0) || r.effect_duration > 1e7) {
                error = "content.db skill_rank has an effect duration out of range";
                return std::nullopt;
            }
            if (const auto c = costs.find(r.guid); c != costs.end()) r.costs = c->second;
            if (r.effect != 0 && r.effect_infinite) {
                if (const auto m = mods.find(r.guid); m != mods.end()) r.mods = m->second;
            }
            ranks_of_skill[sqlite3_column_int64(s, 0)].push_back(std::move(r));
        }
        if (step != SQLITE_DONE) return failed("skill_rank");
    }
    // the gates: (tree, node) -> skills (a requirement that names a slot node: that node)
    std::map<std::pair<int64_t, int64_t>, std::vector<int64_t>> requires_of, requires_nodes_of, exclusive_of;
    {
        const struct { const char* sql; std::map<std::pair<int64_t, int64_t>, std::vector<int64_t>>* into; const char* table; bool slots; } gates[] = {
            {kRequireSql, &requires_of, "skill_node_require", true}, {kExclusiveSql, &exclusive_of, "skill_node_exclusive", false}};
        for (const auto& g : gates) {
            Stmt q(db_, g.sql);
            if (!q.ok()) return failed(g.table);
            int step;
            while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
                sqlite3_stmt* s = q.get();
                for (const int col : {0, 1, 2, 3}) {
                    if (!column_is_int(s, col)) return bad(g.table);
                }
                const std::pair<int64_t, int64_t> key{sqlite3_column_int64(s, 0), sqlite3_column_int64(s, 1)};
                if (g.slots) {
                    if (!column_is_int(s, 4)) return bad(g.table);
                    if (const int64_t slot_node = sqlite3_column_int64(s, 4); slot_node != 0) {
                        requires_nodes_of[key].push_back(slot_node);
                        continue;
                    }
                }
                (*g.into)[key].push_back(sqlite3_column_int64(s, 3));
            }
            if (step != SQLITE_DONE) return failed(g.table);
        }
    }
    // the trees and their nodes
    std::map<int64_t, size_t> tree_index;
    {
        Stmt q(db_, kTreeSql);
        if (!q.ok()) return failed("skill_tree");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (const int col : {0, 3, 4, 5}) {
                if (!column_is_int(s, col)) return bad("skill_tree");
            }
            SkillTreeRow t;
            t.guid = sqlite3_column_int64(s, 0);
            t.name = column_text(s, 1);
            t.kind = column_text(s, 2);
            t.leveling_type_guid = sqlite3_column_int64(s, 3);
            t.class_guid = sqlite3_column_int64(s, 4);
            t.weapon_line_guid = sqlite3_column_int64(s, 5);
            tree_index[t.guid] = out.trees.size();
            out.trees.push_back(std::move(t));
        }
        if (step != SQLITE_DONE) return failed("skill_tree");
    }
    {
        Stmt q(db_, kNodeSql);
        if (!q.ok()) return failed("skill_node");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (const int col : {0, 1, 2, 4, 6, 7, 8, 9, 10, 11, 12}) {
                if (!column_is_int(s, col)) return bad("skill_node");
            }
            const auto tree = tree_index.find(sqlite3_column_int64(s, 0));
            if (tree == tree_index.end()) {
                error = "content.db skill_node names a tree that is none";
                return std::nullopt;
            }
            const int64_t level = sqlite3_column_int64(s, 6), points = sqlite3_column_int64(s, 7);
            if (level < 0 || level > 255 || points < 0 || points > 1000) {
                error = "content.db skill_node has a level or point requirement out of range";
                return std::nullopt;
            }
            SkillNodeRow n;
            n.node = sqlite3_column_int64(s, 1);
            n.ord = static_cast<int>(sqlite3_column_int64(s, 2));
            n.name = column_text(s, 3);
            n.skill = sqlite3_column_int64(s, 4);
            n.skill_name = column_text(s, 5);
            n.level_requirement = static_cast<int>(level);
            n.point_requirement = static_cast<int>(points);
            n.auto_granted = sqlite3_column_int64(s, 8) != 0;
            n.auto_hotbar = sqlite3_column_int64(s, 9) != 0;
            n.all_required = sqlite3_column_int64(s, 10) != 0;
            n.opt = static_cast<int>(sqlite3_column_int64(s, 11));
            n.slot = sqlite3_column_int64(s, 12);
            const std::pair<int64_t, int64_t> key{sqlite3_column_int64(s, 0), n.node};
            if (const auto r = requires_of.find(key); r != requires_of.end()) n.requires_skills = r->second;
            if (const auto r = requires_nodes_of.find(key); r != requires_nodes_of.end()) n.requires_nodes = r->second;
            if (const auto e = exclusive_of.find(key); e != exclusive_of.end()) n.exclusive_skills = e->second;
            if (const auto r = ranks_of_skill.find(n.skill); r != ranks_of_skill.end()) n.ranks = r->second;
            out.trees[tree->second].nodes.push_back(std::move(n));
        }
        if (step != SQLITE_DONE) return failed("skill_node");
    }
    return out;
}

std::optional<ItemWeaponRow> ContentDb::item_weapon(int64_t item_guid, std::string& error) const {
    Stmt q(db_, kItemWeaponSql);
    if (!q.ok()) {
        error = "content.db item_weapon query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_bind_int64(q.get(), 1, item_guid);
    const int step = sqlite3_step(q.get());
    if (step == SQLITE_DONE) return std::nullopt;
    if (step != SQLITE_ROW) {
        error = "content.db item_weapon query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_stmt* s = q.get();
    if (!column_is_int(s, 0) || !column_is_int(s, 1)) {
        error = "content.db item_weapon has a column of the wrong storage class";
        return std::nullopt;
    }
    ItemWeaponRow w;
    w.attack_ability = sqlite3_column_int64(s, 0);
    w.skill_line = sqlite3_column_int64(s, 1);
    w.skill_line_name = column_text(s, 2);
    return w;
}

// ---- plan E1: the NPC population chain and the vendors ---------------------------------------------------------------------------

namespace {

constexpr const char* kNpcAssetSql =
    "SELECT guid, name, asset_ref, archetype_path, faction_guid, aggro_radius, leash_radius, override_aggro, override_leash, scale_min, scale_max, "
    "dialogue_root_guid, interact_component_guid, interaction_def_guid, appearance_guid, dev_only, filter, tags FROM npc_asset ORDER BY guid";
constexpr const char* kNpcAssetLootSql = "SELECT asset_guid, table_guid FROM npc_asset_loot ORDER BY asset_guid, ord";
constexpr const char* kNpcSetMemberAssetSql = "SELECT set_guid, asset_guid, weight FROM npc_asset_set_member ORDER BY set_guid, ord";
constexpr const char* kNpcAssetSetSql = "SELECT guid, tags FROM npc_asset_set";
constexpr const char* kNpcInstanceSql =
    "SELECT guid, name, level_min, level_max, dynamic_leveling, respawn_time, respawn_variance, respawn_rule, patrol_route_guid, ambient_behavior, "
    "min_radius, max_radius, arrival_distance, wander_speed_mult, wander_delay, wander_delay_deviation, speed_expr, snapping_rule, orientation_type, "
    "aggro_radius, override_aggro, area_weight, vendor_guid, interact_component_guid, interact_response_guid, dialogue_guid, group_id, spawn_location_type, "
    "activation_range, blacklisted, num_waypoints, max_angle, follow_distance, formation, idle_anim, align_to_slope, dev_only, filter_override_guid, spawner_priority, tags "
    "FROM npc_instance ORDER BY guid";
constexpr const char* kNpcInstanceSetSql = "SELECT instance_guid, set_guid FROM npc_instance_asset_set ORDER BY instance_guid, ord";
constexpr const char* kNpcInstanceLootSql = "SELECT instance_guid, table_guid FROM npc_instance_loot ORDER BY instance_guid, ord";
constexpr const char* kNpcSetSql = "SELECT guid, name, area_guid, activation_range, blacklisted, dev_only, filter_override_guid, tags FROM npc_set ORDER BY guid";
constexpr const char* kNpcWorldSpawnSql = "SELECT guid, name, culture, map_name, dev_only, filter_override_guid FROM npc_world_spawn ORDER BY guid";
constexpr const char* kNpcFilterSql = "SELECT guid, filter FROM npc_filter ORDER BY guid";
constexpr const char* kNpcGateSql = "SELECT set_guid, source FROM npc_gate ORDER BY set_guid, source";
constexpr const char* kNpcSetMemberSql = "SELECT set_guid, key, instance_guid, x, y, z, yaw, random_rotation FROM npc_set_member ORDER BY set_guid, key";
constexpr const char* kNpcPlacementSql = "SELECT spawn_guid, key, set_guid, x, y, z, yaw, min_level, max_level FROM npc_placement ORDER BY spawn_guid, key";
constexpr const char* kNpcAreaSql = "SELECT guid, name, min_spawns, max_spawns FROM npc_area ORDER BY guid";
constexpr const char* kNpcRouteSql =
    "SELECT guid, name, looping, start_closest, relative_city_node, relative_encounter, tx, ty, tz, qx, qy, qz, qw, sx, sy, sz, points, waypoints, pauses, pathing_set "
    "FROM npc_route ORDER BY guid";
constexpr const char* kNpcAreaCircleSql = "SELECT area_guid, x, y, z, extent, weight, max_spawns FROM npc_area_circle ORDER BY area_guid, ord";
constexpr const char* kVendorByGuidSql = "SELECT guid, name FROM vendor_def WHERE guid = ?1";
constexpr const char* kVendorByNameSql = "SELECT guid, name FROM vendor_def WHERE name = ?1";
constexpr const char* kVendorNamesWithPrefixSql = "SELECT name FROM vendor_def WHERE substr(name, 1, length(?1)) = ?1 ORDER BY name";
constexpr const char* kVendorInventoriesSql =
    "SELECT d.inventory_guid, i.name FROM vendor_def_inventory d LEFT JOIN vendor_inventory i ON i.guid = d.inventory_guid WHERE d.vendor_guid = ?1 ORDER BY d.ord";
constexpr const char* kVendorListingSql = "SELECT item_guid, offers, hidden FROM vendor_listing WHERE inventory_guid = ?1 ORDER BY ord";
constexpr const char* kGmItemSql = "SELECT guid, name, max_stack_size FROM item WHERE name LIKE 'GM%' OR name LIKE '%PTR%' ORDER BY guid";
constexpr const char* kMountSql =
    "SELECT item_guid, item_name, kind, blueprint_path, blueprint, activation, cast_ability_guid, level, ground_pct, flying_pct, water_pct, health_pct, mule, "
    "crate_capacity, tradeable, description FROM mount ORDER BY item_name";
constexpr const char* kMountStatSql = "SELECT level, stat_guid, stat_name, value FROM mount_stat ORDER BY level, stat_guid";
constexpr const char* kMountAbilitySql = "SELECT ability_guid, name, role, usable_while_mounted, auto_dismount FROM mount_ability ORDER BY name";
constexpr const char* kMountEffectSql =
    "SELECT effect_guid, name, kind, tier, stat_guid, value, relative, infinite, duration, force_dismount FROM mount_effect ORDER BY name";

/// A JSON array of numbers ("[1,2.5]") and one of [x, y, z] triples, as contentc writes a route.
bool parse_number_array(const std::string& text, std::vector<double>& out) {
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (!j.is_array()) return false;
    for (const auto& v : j) {
        if (!v.is_number()) return false;
        out.push_back(v.get<double>());
    }
    return true;
}
// -- CoA x C Y B --

bool parse_vec3_array(const std::string& text, std::vector<std::array<double, 3>>& out) {
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (!j.is_array()) return false;
    for (const auto& v : j) {
        if (!v.is_array() || v.size() != 3 || !v[0].is_number() || !v[1].is_number() || !v[2].is_number()) return false;
        out.push_back({v[0].get<double>(), v[1].get<double>(), v[2].get<double>()});
    }
    return true;
}

/// A JSON array of strings ("[\"a\",\"b\"]"), as contentc writes tags.
bool parse_string_array(const std::string& text, std::vector<std::string>& out) {
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (!j.is_array()) return false;
    for (const auto& v : j) {
        if (!v.is_string()) return false;
        out.push_back(v.get<std::string>());
    }
    return true;
}

/// A PopulationFilter as contentc version 9 writes it (npc_asset.filter, npc_filter.filter).
bool parse_pop_filter(const std::string& text, PopFilter& out) {
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (!j.is_object()) return false;
    const auto strings = [&](const char* key, std::vector<std::string>& v) {
        const auto it = j.find(key);
        if (it == j.end() || !it->is_array()) return false;
        for (const auto& e : *it) {
            if (!e.is_string()) return false;
            v.push_back(e.get<std::string>());
        }
        return true;
    };
    const auto ints = [&](const char* key, std::vector<int64_t>& v) {
        const auto it = j.find(key);
        if (it == j.end() || !it->is_array()) return false;
        for (const auto& e : *it) {
            if (!e.is_number_integer()) return false;
            v.push_back(e.get<int64_t>());
        }
        return true;
    };
    const auto number = [&](const char* key, double& v) {
        const auto it = j.find(key);
        if (it == j.end() || !it->is_number()) return false;
        v = it->get<double>();
        return true;
    };
    const auto text_of = [&](const char* key, std::string& v) {
        const auto it = j.find(key);
        if (it == j.end() || !it->is_string()) return false;
        v = it->get<std::string>();
        return true;
    };
    if (!(strings("biomes", out.biomes) && strings("cultures", out.cultures) && ints("node_ids", out.node_ids) && text_of("node_level_min", out.node_level_min) &&
          text_of("node_level_max", out.node_level_max) && strings("node_types", out.node_types) && strings("required_tags", out.required_tags) &&
          strings("seasons", out.seasons) && number("time_of_day_start", out.time_of_day_start) && number("time_of_day_end", out.time_of_day_end) &&
          strings("weather", out.weather) && ints("zones_of_influence", out.zones))) {
        return false;
    }
    // the despawning strategy: contentc writes it only when it is not the default, so a filter without the keys takes its NPC out at once (Immediate), as a file of an older contentc says
    if (const auto it = j.find("despawn"); it != j.end()) {
        if (!it->is_string()) return false;
        const std::string name = it->get<std::string>();
        if (name == "Immediate") out.despawn = Despawn::Immediate;
        else if (name == "Timed") out.despawn = Despawn::Timed;
        else if (name == "NoRespawns") out.despawn = Despawn::NoRespawns;
        else return false;
    }
    const auto optional_number = [&](const char* key, double& v) {
        const auto it = j.find(key);
        if (it == j.end()) return true;
        if (!it->is_number()) return false;
        v = it->get<double>();
        return true;
    };
    return optional_number("phase_out_min", out.phase_out_min) && optional_number("phase_out_max", out.phase_out_max);
}

/// A JSON array of integers ("[1,2]"), as contentc writes the offers.
bool parse_int_array(const std::string& text, std::vector<int64_t>& out) {
    size_t i = 0;
    const auto skip = [&] { while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i; };
    skip();
    if (i >= text.size() || text[i] != '[') return false;
    ++i;
    skip();
    if (i < text.size() && text[i] == ']') return i + 1 == text.size();
    while (i < text.size()) {
        skip();
        const size_t start = i;
        if (i < text.size() && (text[i] == '-' || text[i] == '+')) ++i;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') ++i;
        if (i == start) return false;
        out.push_back(std::strtoll(text.substr(start, i - start).c_str(), nullptr, 10));
        skip();
        if (i < text.size() && text[i] == ',') {
            ++i;
            continue;
        }
        if (i < text.size() && text[i] == ']') return i + 1 == text.size();
        return false;
    }
    return false;
}

}  // namespace

std::optional<PopulationData> ContentDb::population_data(std::string& error) const {
    PopulationData out;
    const auto bad = [&](const char* table) {
        error = std::string("content.db ") + table + " has a column of the wrong storage class";
        return std::nullopt;
    };
    const auto failed = [&](const char* what) {
        error = std::string("content.db ") + what + " query failed: " + db_message(db_) +
                " (the NPC population tables are contentc version 9's: rebuild the file with this checkout's contentc)";
        return std::nullopt;
    };
    {   // assets
        Stmt q(db_, kNpcAssetSql);
        if (!q.ok()) return failed("npc_asset");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (const int col : {0, 4, 7, 8, 11, 12, 13, 14, 15}) {
                if (!column_is_int(s, col)) return bad("npc_asset");
            }
            for (const int col : {5, 6, 9, 10}) {
                if (!column_is_real(s, col)) return bad("npc_asset");
            }
            NpcAssetRow a;
            a.guid = sqlite3_column_int64(s, 0);
            a.name = column_text(s, 1);
            a.asset_ref = column_text(s, 2);
            a.archetype_path = column_text(s, 3);
            a.faction = sqlite3_column_int64(s, 4);
            a.aggro_radius = sqlite3_column_double(s, 5);
            a.leash_radius = sqlite3_column_double(s, 6);
            a.override_aggro = sqlite3_column_int64(s, 7) != 0;
            a.override_leash = sqlite3_column_int64(s, 8) != 0;
            a.scale_min = sqlite3_column_double(s, 9);
            a.scale_max = sqlite3_column_double(s, 10);
            a.dialogue_root = sqlite3_column_int64(s, 11);
            a.interact_component = sqlite3_column_int64(s, 12);
            a.interaction_def = sqlite3_column_int64(s, 13);
            a.appearance = sqlite3_column_int64(s, 14);
            a.dev_only = sqlite3_column_int64(s, 15) != 0;
            if (!parse_pop_filter(column_text(s, 16), a.filter) || !parse_string_array(column_text(s, 17), a.tags)) return bad("npc_asset");
            out.assets[a.guid] = std::move(a);
        }
        if (step != SQLITE_DONE) return failed("npc_asset");
    }
    {
        Stmt q(db_, kNpcAssetLootSql);
        if (!q.ok()) return failed("npc_asset_loot");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            if (!column_is_int(q.get(), 0) || !column_is_int(q.get(), 1)) return bad("npc_asset_loot");
            if (const auto it = out.assets.find(sqlite3_column_int64(q.get(), 0)); it != out.assets.end()) it->second.loot_tables.push_back(sqlite3_column_int64(q.get(), 1));
        }
        if (step != SQLITE_DONE) return failed("npc_asset_loot");
    }
    {   // asset sets (a set with no member is a set all the same)
        Stmt q(db_, kNpcAssetSetSql);
        if (!q.ok()) return failed("npc_asset_set");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            if (!column_is_int(q.get(), 0)) return bad("npc_asset_set");
            const int64_t guid = sqlite3_column_int64(q.get(), 0);
            out.asset_sets[guid];
            std::vector<std::string> tags;
            if (!parse_string_array(column_text(q.get(), 1), tags)) return bad("npc_asset_set");
            if (!tags.empty()) out.asset_set_tags[guid] = std::move(tags);
        }
        if (step != SQLITE_DONE) return failed("npc_asset_set");
    }
    {
        Stmt q(db_, kNpcSetMemberAssetSql);
        if (!q.ok()) return failed("npc_asset_set_member");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            if (!column_is_int(q.get(), 0) || !column_is_int(q.get(), 1) || !column_is_real(q.get(), 2)) return bad("npc_asset_set_member");
            out.asset_sets[sqlite3_column_int64(q.get(), 0)].push_back({sqlite3_column_int64(q.get(), 1), sqlite3_column_double(q.get(), 2)});
        }
        if (step != SQLITE_DONE) return failed("npc_asset_set_member");
    }
    {   // instances
        Stmt q(db_, kNpcInstanceSql);
        if (!q.ok()) return failed("npc_instance");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (const int col : {0, 2, 3, 4, 8, 20, 22, 23, 24, 25, 26, 29, 30, 35, 36, 37}) {
                if (!column_is_int(s, col)) return bad("npc_instance");
            }
            for (const int col : {5, 6, 10, 11, 12, 13, 14, 15, 19, 21, 28, 31, 32}) {
                if (!column_is_real(s, col)) return bad("npc_instance");
            }
            NpcInstanceRow r;
            r.guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.level_min = static_cast<int>(sqlite3_column_int64(s, 2));
            r.level_max = static_cast<int>(sqlite3_column_int64(s, 3));
            r.dynamic_leveling = sqlite3_column_int64(s, 4) != 0;
            r.respawn_time = sqlite3_column_double(s, 5);
            r.respawn_variance = sqlite3_column_double(s, 6);
            r.respawn_rule = column_text(s, 7);
            r.patrol_route = sqlite3_column_int64(s, 8);
            r.ambient_behavior = column_text(s, 9);
            r.min_radius = sqlite3_column_double(s, 10);
            r.max_radius = sqlite3_column_double(s, 11);
            r.arrival_distance = sqlite3_column_double(s, 12);
            r.wander_speed_mult = sqlite3_column_double(s, 13);
            r.wander_delay = sqlite3_column_double(s, 14);
            r.wander_delay_deviation = sqlite3_column_double(s, 15);
            r.speed_expr = column_text(s, 16);
            r.snapping_rule = column_text(s, 17);
            r.orientation_type = column_text(s, 18);
            r.aggro_radius = sqlite3_column_double(s, 19);
            r.override_aggro = sqlite3_column_int64(s, 20) != 0;
            r.area_weight = sqlite3_column_double(s, 21);
            r.vendor = sqlite3_column_int64(s, 22);
            r.interact_component = sqlite3_column_int64(s, 23);
            r.interact_response = sqlite3_column_int64(s, 24);
            r.dialogue = sqlite3_column_int64(s, 25);
            r.group_id = sqlite3_column_int64(s, 26);
            r.spawn_location_type = column_text(s, 27);
            r.activation_range = sqlite3_column_double(s, 28);
            r.blacklisted = sqlite3_column_int64(s, 29) != 0;
            r.num_waypoints = static_cast<int>(sqlite3_column_int64(s, 30));
            r.max_angle = sqlite3_column_double(s, 31);
            r.follow_distance = sqlite3_column_double(s, 32);
            r.formation = column_text(s, 33);
            r.idle_anim = column_text(s, 34);
            r.align_to_slope = sqlite3_column_int64(s, 35) != 0;
            r.dev_only = sqlite3_column_int64(s, 36) != 0;
            r.filter_override = sqlite3_column_int64(s, 37);
            r.spawner_priority = column_text(s, 38);
            if (!parse_string_array(column_text(s, 39), r.tags)) return bad("npc_instance");
            out.instances[r.guid] = std::move(r);
        }
        if (step != SQLITE_DONE) return failed("npc_instance");
    }
    for (const auto& [sql, table, loot] : {std::tuple{kNpcInstanceSetSql, "npc_instance_asset_set", false}, std::tuple{kNpcInstanceLootSql, "npc_instance_loot", true}}) {
        Stmt q(db_, sql);
        if (!q.ok()) return failed(table);
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            if (!column_is_int(q.get(), 0) || !column_is_int(q.get(), 1)) return bad(table);
            const auto it = out.instances.find(sqlite3_column_int64(q.get(), 0));
            if (it == out.instances.end()) continue;
            (loot ? it->second.loot_tables : it->second.asset_sets).push_back(sqlite3_column_int64(q.get(), 1));
        }
        if (step != SQLITE_DONE) return failed(table);
    }
    {   // quests slice 0 (contentc version 17): the conversation root of an instance; a file without the table has none
        Stmt q(db_, "SELECT source_guid, root_guid FROM npc_dialogue WHERE source_kind = 'instance'");
        if (q.ok()) {
            int step;
            while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
                if (!column_is_int(q.get(), 0) || !column_is_int(q.get(), 1)) return bad("npc_dialogue");
                const auto it = out.instances.find(sqlite3_column_int64(q.get(), 0));
                if (it != out.instances.end()) it->second.dialogue_root = sqlite3_column_int64(q.get(), 1);
            }
            if (step != SQLITE_DONE) return failed("npc_dialogue");
        }
    }
    {   // sets and their members
        Stmt q(db_, kNpcSetSql);
        if (!q.ok()) return failed("npc_set");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 2) || !column_is_real(s, 3) || !column_is_int(s, 4) || !column_is_int(s, 5) || !column_is_int(s, 6)) return bad("npc_set");
            NpcSetRow r;
            r.guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.area = sqlite3_column_int64(s, 2);
            r.activation_range = sqlite3_column_double(s, 3);
            r.blacklisted = sqlite3_column_int64(s, 4) != 0;
            r.dev_only = sqlite3_column_int64(s, 5) != 0;
            r.filter_override = sqlite3_column_int64(s, 6);
            if (!parse_string_array(column_text(s, 7), r.tags)) return bad("npc_set");
            out.sets[r.guid] = std::move(r);
        }
        if (step != SQLITE_DONE) return failed("npc_set");
    }
    {   // world spawns, the filters and the gates (contentc version 9)
        Stmt q(db_, kNpcWorldSpawnSql);
        if (!q.ok()) return failed("npc_world_spawn");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 4) || !column_is_int(s, 5)) return bad("npc_world_spawn");
            NpcWorldSpawn w;
            w.guid = sqlite3_column_int64(s, 0);
            w.name = column_text(s, 1);
            w.culture = column_text(s, 2);
            w.map_name = column_text(s, 3);
            w.dev_only = sqlite3_column_int64(s, 4) != 0;
            w.filter_override = sqlite3_column_int64(s, 5);
            out.world_spawns[w.guid] = std::move(w);
        }
        if (step != SQLITE_DONE) return failed("npc_world_spawn");
    }
    {
        Stmt q(db_, kNpcFilterSql);
        if (!q.ok()) return failed("npc_filter");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            if (!column_is_int(q.get(), 0)) return bad("npc_filter");
            PopFilter f;
            if (!parse_pop_filter(column_text(q.get(), 1), f)) return bad("npc_filter");
            out.filters[sqlite3_column_int64(q.get(), 0)] = std::move(f);
        }
        if (step != SQLITE_DONE) return failed("npc_filter");
    }
    {
        Stmt q(db_, kNpcGateSql);
        if (!q.ok()) return failed("npc_gate");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            if (!column_is_int(q.get(), 0)) return bad("npc_gate");
            out.gates[sqlite3_column_int64(q.get(), 0)].push_back(column_text(q.get(), 1));
        }
        if (step != SQLITE_DONE) return failed("npc_gate");
    }
    {
        Stmt q(db_, kNpcSetMemberSql);
        if (!q.ok()) return failed("npc_set_member");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1) || !column_is_int(s, 2) || !column_is_real(s, 3) || !column_is_real(s, 4) || !column_is_real(s, 5) ||
                !column_is_real(s, 6) || !column_is_int(s, 7)) {
                return bad("npc_set_member");
            }
            const auto it = out.sets.find(sqlite3_column_int64(s, 0));
            if (it == out.sets.end()) continue;
            NpcSetMember m;
            m.key = sqlite3_column_int64(s, 1);
            m.instance = sqlite3_column_int64(s, 2);
            m.x = sqlite3_column_double(s, 3);
            m.y = sqlite3_column_double(s, 4);
            m.z = sqlite3_column_double(s, 5);
            m.yaw = sqlite3_column_double(s, 6);
            m.random_rotation = sqlite3_column_int64(s, 7) != 0;
            it->second.members.push_back(m);
        }
        if (step != SQLITE_DONE) return failed("npc_set_member");
    }
    {   // placements
        Stmt q(db_, kNpcPlacementSql);
        if (!q.ok()) return failed("npc_placement");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1) || !column_is_int(s, 2) || !column_is_real(s, 3) || !column_is_real(s, 4) || !column_is_real(s, 5) ||
                !column_is_real(s, 6) || !column_is_int(s, 7) || !column_is_int(s, 8)) {
                return bad("npc_placement");
            }
            NpcPlacement p;
            p.spawn = sqlite3_column_int64(s, 0);
            p.key = sqlite3_column_int64(s, 1);
            p.set = sqlite3_column_int64(s, 2);
            p.x = sqlite3_column_double(s, 3);
            p.y = sqlite3_column_double(s, 4);
            p.z = sqlite3_column_double(s, 5);
            p.yaw = sqlite3_column_double(s, 6);
            p.min_level = static_cast<int>(sqlite3_column_int64(s, 7));
            p.max_level = static_cast<int>(sqlite3_column_int64(s, 8));
            out.placements.push_back(p);
        }
        if (step != SQLITE_DONE) return failed("npc_placement");
    }
    {   // patrol routes (contentc version 8)
        Stmt q(db_, kNpcRouteSql);
        if (!q.ok()) return failed("npc_route");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (const int col : {0, 2, 3, 4, 5}) {
                if (!column_is_int(s, col)) return bad("npc_route");
            }
            for (int col = 6; col <= 15; ++col) {
                if (!column_is_real(s, col)) return bad("npc_route");
            }
            NpcRouteRow r;
            r.guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.looping = sqlite3_column_int64(s, 2) != 0;
            r.start_closest = sqlite3_column_int64(s, 3) != 0;
            r.relative_city_node = sqlite3_column_int64(s, 4) != 0;
            r.relative_encounter = sqlite3_column_int64(s, 5) != 0;
            double* v[10] = {&r.tx, &r.ty, &r.tz, &r.qx, &r.qy, &r.qz, &r.qw, &r.sx, &r.sy, &r.sz};
            for (int i = 0; i < 10; ++i) *v[i] = sqlite3_column_double(s, 6 + i);
            if (!parse_vec3_array(column_text(s, 16), r.points) || !parse_vec3_array(column_text(s, 17), r.waypoints) || !parse_number_array(column_text(s, 18), r.pauses)) return bad("npc_route");
            r.pathing_set = column_text(s, 19);
            out.routes[r.guid] = std::move(r);
        }
        if (step != SQLITE_DONE) return failed("npc_route");
    }
    {   // areas and their circles
        Stmt q(db_, kNpcAreaSql);
        if (!q.ok()) return failed("npc_area");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 2) || !column_is_int(s, 3)) return bad("npc_area");
            NpcAreaRow a;
            a.guid = sqlite3_column_int64(s, 0);
            a.name = column_text(s, 1);
            a.min_spawns = static_cast<int>(sqlite3_column_int64(s, 2));
            a.max_spawns = static_cast<int>(sqlite3_column_int64(s, 3));
            out.areas[a.guid] = std::move(a);
        }
        if (step != SQLITE_DONE) return failed("npc_area");
    }
    {
        Stmt q(db_, kNpcAreaCircleSql);
        if (!q.ok()) return failed("npc_area_circle");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_real(s, 1) || !column_is_real(s, 2) || !column_is_real(s, 3) || !column_is_real(s, 4) || !column_is_real(s, 5) ||
                !column_is_int(s, 6)) {
                return bad("npc_area_circle");
            }
            const auto it = out.areas.find(sqlite3_column_int64(s, 0));
            if (it == out.areas.end()) continue;
            NpcAreaCircle c;
            c.x = sqlite3_column_double(s, 1);
            c.y = sqlite3_column_double(s, 2);
            c.z = sqlite3_column_double(s, 3);
            c.extent = sqlite3_column_double(s, 4);
            c.weight = sqlite3_column_double(s, 5);
            c.max_spawns = sqlite3_column_int64(s, 6);
            it->second.circles.push_back(c);
        }
        if (step != SQLITE_DONE) return failed("npc_area_circle");
    }
    return out;
}
// C:Y:B + C-O-A

namespace {

std::optional<VendorDefRow> read_vendor(sqlite3* db, const char* sql, const std::string* name, int64_t guid, std::string& error) {
    const auto failed = [&](const char* what) {
        error = std::string("content.db ") + what + " query failed: " + db_message(db) +
                " (the vendor tables are contentc version 8's: rebuild the file with this checkout's contentc)";
        return std::nullopt;
    };
    VendorDefRow out;
    {
        Stmt q(db, sql);
        if (!q.ok()) return failed("vendor_def");
        if (name) sqlite3_bind_text(q.get(), 1, name->c_str(), static_cast<int>(name->size()), SQLITE_TRANSIENT);
        else sqlite3_bind_int64(q.get(), 1, guid);
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_DONE) return std::nullopt;
        if (step != SQLITE_ROW) return failed("vendor_def");
        if (!column_is_int(q.get(), 0)) {
            error = "content.db vendor_def has a column of the wrong storage class";
            return std::nullopt;
        }
        out.guid = sqlite3_column_int64(q.get(), 0);
        out.name = column_text(q.get(), 1);
    }
    {
        Stmt q(db, kVendorInventoriesSql);
        if (!q.ok()) return failed("vendor_def_inventory");
        sqlite3_bind_int64(q.get(), 1, out.guid);
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            if (!column_is_int(q.get(), 0)) {
                error = "content.db vendor_def_inventory has a column of the wrong storage class";
                return std::nullopt;
            }
            VendorInventoryRow inv;
            inv.guid = sqlite3_column_int64(q.get(), 0);
            inv.name = column_text(q.get(), 1);
            out.inventories.push_back(std::move(inv));
        }
        if (step != SQLITE_DONE) return failed("vendor_def_inventory");
    }
    for (VendorInventoryRow& inv : out.inventories) {
        Stmt q(db, kVendorListingSql);
        if (!q.ok()) return failed("vendor_listing");
        sqlite3_bind_int64(q.get(), 1, inv.guid);
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            if (!column_is_int(q.get(), 0) || !column_is_text(q.get(), 1) || !column_is_int(q.get(), 2)) {
                error = "content.db vendor_listing has a column of the wrong storage class";
                return std::nullopt;
            }
            VendorListing l;
            l.item = sqlite3_column_int64(q.get(), 0);
            if (!parse_int_array(column_text(q.get(), 1), l.offers)) {
                error = "content.db vendor_listing has offers that are no JSON array of integers";
                return std::nullopt;
            }
            l.hidden = sqlite3_column_int64(q.get(), 2) != 0;
            inv.listings.push_back(std::move(l));
        }
        if (step != SQLITE_DONE) return failed("vendor_listing");
    }
    return out;
}

}  // namespace

std::optional<VendorDefRow> ContentDb::vendor_def(int64_t guid, std::string& error) const { return read_vendor(db_, kVendorByGuidSql, nullptr, guid, error); }

std::optional<CombatRows> ContentDb::combat_rows(std::string& error) const {
    CombatRows out;
    const auto failed = [&](const char* what) {
        error = std::string("content.db ") + what + " query failed: " + db_message(db_) +
                " (the combat tables are contentc version 9's: rebuild the file with this checkout's contentc)";
        return std::nullopt;
    };
    {
        Stmt q(db_, "SELECT key, stat_guid FROM combat_profile");
        if (!q.ok()) return failed("combat_profile");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) out.profile[column_text(q.get(), 0)] = sqlite3_column_int64(q.get(), 1);
        if (step != SQLITE_DONE) return failed("combat_profile");
    }
    {
        Stmt q(db_, "SELECT tag, damage, damage_mult, damage_add_mult, mitigation FROM combat_element ORDER BY tag");
        if (!q.ok()) return failed("combat_element");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            CombatRows::Element e;
            e.tag = column_text(q.get(), 0);
            e.damage = sqlite3_column_int64(q.get(), 1);
            e.damage_mult = sqlite3_column_int64(q.get(), 2);
            e.damage_add_mult = sqlite3_column_int64(q.get(), 3);
            e.mitigation = sqlite3_column_int64(q.get(), 4);
            out.elements.push_back(std::move(e));
        }
        if (step != SQLITE_DONE) return failed("combat_element");
    }
    {
        Stmt q(db_, "SELECT key, value FROM combat_config");
        if (!q.ok()) return failed("combat_config");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) out.config[column_text(q.get(), 0)] = sqlite3_column_double(q.get(), 1);
        if (step != SQLITE_DONE) return failed("combat_config");
    }
    {
        Stmt q(db_, "SELECT guid, permissions FROM relationship");
        if (!q.ok()) return failed("relationship");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) out.permissions[sqlite3_column_int64(q.get(), 0)] = static_cast<int>(sqlite3_column_int64(q.get(), 1));
        if (step != SQLITE_DONE) return failed("relationship");
    }
    {
        Stmt q(db_, "SELECT alignment, other, relationship FROM alignment_relation");
        if (!q.ok()) return failed("alignment_relation");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            out.relation[sqlite3_column_int64(q.get(), 0)][sqlite3_column_int64(q.get(), 1)] = sqlite3_column_int64(q.get(), 2);
        }
        if (step != SQLITE_DONE) return failed("alignment_relation");
    }
    if (out.profile.empty() || out.elements.empty()) {
        error = "content.db has no combat profile (the combat tables are empty)";
        return std::nullopt;
    }
    return out;
}

namespace {
// CoA : C:Y:B

std::vector<int64_t> int_list(const nlohmann::json& j, const char* key) {
    std::vector<int64_t> out;
    const auto it = j.find(key);
    if (it != j.end() && it->is_array()) {
        for (const auto& v : *it) out.push_back(v.is_number() ? v.get<int64_t>() : 0);
    }
    return out;
}

std::vector<double> number_list(const nlohmann::json& j, const char* key) {
    std::vector<double> out;
    const auto it = j.find(key);
    if (it != j.end() && it->is_array()) {
        for (const auto& v : *it) out.push_back(v.is_number() ? v.get<double>() : 0.0);
    }
    return out;
}

int64_t int_of(const nlohmann::json& j, const char* key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_number() ? it->get<int64_t>() : 0;
}

std::string str_of(const nlohmann::json& j, const char* key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::string lower_case(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/// A tag query of vendor_modifier.filter or vendor_sell_filter.filter ({"tok": [..], "tags": [..]}); `present` stays false for '' and for text that is no query.
TagQuery parse_tag_query(const std::string& text) {
    TagQuery q;
    if (text.empty()) return q;
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return q;
    q.tok = int_list(j, "tok");
    const auto it = j.find("tags");
    if (it != j.end() && it->is_array()) {
        for (const auto& v : *it) q.tags.push_back(v.is_string() ? lower_case(v.get<std::string>()) : std::string());
    }
    q.present = q.tok.size() >= 2 && q.tok[1] != 0;
    return q;
}

/// A JSON array of integers (the text of a column); empty for anything else.
std::vector<int64_t> int_array(const std::string& text) {
    std::vector<int64_t> out;
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_array()) return out;
    for (const auto& v : j) out.push_back(v.is_number() ? v.get<int64_t>() : 0);
    return out;
}

}  // namespace

std::optional<std::map<int64_t, LootTable>> ContentDb::loot_tables(const std::vector<int64_t>& roots, std::string& error) const {
    Stmt q(db_, "SELECT name, data FROM loot_table WHERE guid = ?1");
    if (!q.ok()) {
        error = "content.db loot_table query failed: " + db_message(db_) +
                " (the reward tables are contentc version 10's: rebuild the file with this checkout's contentc)";
        return std::nullopt;
    }
    std::map<int64_t, LootTable> out;
    std::vector<int64_t> todo(roots.begin(), roots.end());
    while (!todo.empty()) {
        const int64_t guid = todo.back();
        todo.pop_back();
        if (guid == 0 || out.count(guid)) continue;
        sqlite3_reset(q.get());
        sqlite3_bind_int64(q.get(), 1, guid);
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_DONE) continue;
        if (step != SQLITE_ROW) {
            error = "content.db loot_table query failed: " + db_message(db_);
            return std::nullopt;
        }
        LootTable t;
        t.guid = guid;
        t.name = column_text(q.get(), 0);
        const nlohmann::json j = nlohmann::json::parse(column_text(q.get(), 1), nullptr, false);
        if (!j.is_object()) {
            error = "content.db loot_table " + t.name + " (" + std::to_string(guid) + ") holds no JSON object";
            return std::nullopt;
        }
        t.pred = int_of(j, "pred");
        t.algo = str_of(j, "algo");
        t.n = int_of(j, "n");
        t.subs = int_list(j, "subs");
        t.w = number_list(j, "w");
        t.pct = int_list(j, "pct");
        t.xw = int_list(j, "xw");
        if (const auto cs = j.find("c"); cs != j.end() && cs->is_array()) {
            for (const auto& cj : *cs) {
                LootContainer c;
                c.grant = str_of(cj, "grant");
                c.algo = str_of(cj, "algo");
                c.pred = int_of(cj, "pred");
                c.n = int_of(cj, "n");
                c.w = number_list(cj, "w");
                c.pct = int_list(cj, "pct");
                c.xw = int_list(cj, "xw");
                if (const auto rs = cj.find("r"); rs != cj.end() && rs->is_array()) {
                    for (const auto& rj : *rs) {
                        LootReward r;
                        if (const auto xs = rj.find("xp"); xs != rj.end() && xs->is_array()) {
                            for (const auto& xj : *xs) r.xp.push_back({str_of(xj, "type"), int_of(xj, "expr")});
                        }
                        if (const auto is = rj.find("items"); is != rj.end() && is->is_array()) {
                            for (const auto& ij : *is) r.items.push_back({int_of(ij, "item"), int_of(ij, "variation"), int_of(ij, "qty")});
                        }
                        if (const auto cu = rj.find("currency"); cu != rj.end() && cu->is_array()) {
                            for (const auto& uj : *cu) r.currency.push_back({int_of(uj, "currency"), int_of(uj, "amount")});
                        }
                        c.rewards.push_back(std::move(r));
                    }
                }
                t.containers.push_back(std::move(c));
            }
        }
        for (const int64_t sub : t.subs) todo.push_back(sub);
        out.emplace(guid, std::move(t));
    }
    return out;
}

std::optional<int64_t> ContentDb::xp_rule(const std::string& key, std::string& error) const {
    Stmt q(db_, "SELECT expr FROM xp_rule WHERE key = ?1");
    if (!q.ok()) {
        error = "content.db xp_rule query failed: " + db_message(db_) + " (the reward tables are contentc version 10's: rebuild the file with this checkout's contentc)";
        return std::nullopt;
    }
    sqlite3_bind_text(q.get(), 1, key.c_str(), static_cast<int>(key.size()), SQLITE_TRANSIENT);
    const int step = sqlite3_step(q.get());
    if (step == SQLITE_ROW) return sqlite3_column_int64(q.get(), 0);
    if (step == SQLITE_DONE) return int64_t{0};
    error = "content.db xp_rule query failed: " + db_message(db_);
    return std::nullopt;
}

std::optional<VendorDefRow> ContentDb::vendor_def_named(const std::string& name, std::string& error) const {
    return read_vendor(db_, kVendorByNameSql, &name, 0, error);
}
// (CoA + C Y B)

std::optional<std::vector<VendorDefRow>> ContentDb::vendor_defs_with_prefix(const std::string& prefix, std::string& error) const {
    std::vector<std::string> names;
    {
        Stmt q(db_, kVendorNamesWithPrefixSql);
        if (!q.ok()) {
            error = "content.db vendor_def query failed: " + db_message(db_) + " (the vendor tables are contentc version 8's: rebuild the file with this checkout's contentc)";
            return std::nullopt;
        }
        sqlite3_bind_text(q.get(), 1, prefix.c_str(), static_cast<int>(prefix.size()), SQLITE_TRANSIENT);
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) names.push_back(column_text(q.get(), 0));
        if (step != SQLITE_DONE) {
            error = "content.db vendor_def query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    std::vector<VendorDefRow> out;
    for (const std::string& n : names) {
        auto row = read_vendor(db_, kVendorByNameSql, &n, 0, error);
        if (!row) {
            if (error.empty()) continue;
            return std::nullopt;
        }
        out.push_back(std::move(*row));
    }
    return out;
}

std::optional<std::vector<GmItemRow>> ContentDb::gm_items(std::string& error) const {
    Stmt q(db_, kGmItemSql);
    if (!q.ok()) {
        error = "content.db item query failed: " + db_message(db_);
        return std::nullopt;
    }
    std::vector<GmItemRow> out;
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        if (!column_is_int(q.get(), 0) || !column_is_int(q.get(), 2)) {
            error = "content.db item has a column of the wrong storage class";
            return std::nullopt;
        }
        GmItemRow r;
        r.guid = sqlite3_column_int64(q.get(), 0);
        r.name = column_text(q.get(), 1);
        r.max_stack = static_cast<int>(sqlite3_column_int64(q.get(), 2));
        out.push_back(std::move(r));
    }
    if (step != SQLITE_DONE) {
        error = "content.db item query failed: " + db_message(db_);
        return std::nullopt;
    }
    return out;
}

const MountRow* MountData::find(int64_t item) const {
    for (const MountRow& m : mounts)
        if (m.item == item) return &m;
    return nullptr;
}

double MountData::stat_at(int level, int64_t stat, double fallback) const {
    for (const MountStatRow& r : stats)
        if (r.level == level && r.stat == stat) return r.value;
    return fallback;
}

const MountAbilityRow* MountData::ability(int64_t guid) const {
    for (const MountAbilityRow& a : abilities)
        if (a.ability == guid) return &a;
    return nullptr;
}

const MountAbilityRow* MountData::ability_with_role(const std::string& role) const {
    for (const MountAbilityRow& a : abilities)
        if (a.role == role) return &a;
    return nullptr;
}

const MountEffectRow* MountData::road(int tier) const {
    for (const MountEffectRow& e : effects)
        if (e.kind == "road" && e.tier == tier) return &e;
    return nullptr;
}

const MountEffectRow* MountData::dash() const {
    for (const MountEffectRow& e : effects)
        if (e.kind == "dash") return &e;
    return nullptr;
}

namespace {

// The item names of the mounts the game retired carry a marker ("RETIRED_Deer", "RETIRED_CorralesFox"): the nameplate shows the name without it, with a space between the words
// of a name written in one piece ("Corrales Fox").  Every other name is kept as the data gives it.
std::string shown_mount_name(const std::string& name) {
    static const std::string kRetired = "RETIRED_";
    if (name.size() <= kRetired.size() || name.compare(0, kRetired.size(), kRetired) != 0) return name;
    std::string shown;
    for (const char c : name.substr(kRetired.size())) {
        if (!shown.empty() && std::isupper(static_cast<unsigned char>(c)) && std::islower(static_cast<unsigned char>(shown.back()))) shown += ' ';
        shown += c;
    }
    return shown;
}

}  // namespace

namespace {

/// A condition as the JSON object the tables hold ({"tok": [...], "q": [{...}]}); false when it does not read.
bool parse_requirement_object(const nlohmann::json& j, DialogueRequirement& out) {
    out = DialogueRequirement{};
    if (!j.is_object()) return false;
    const auto tok = j.find("tok");
    const auto q = j.find("q");
    if (tok == j.end() || !tok->is_array() || q == j.end() || !q->is_array()) return false;
    for (const auto& t : *tok) {
        if (!t.is_number_integer()) return false;
        out.tokens.push_back(t.get<int>());
    }
    const auto str = [](const nlohmann::json& o, const char* key) { const auto it = o.find(key); return it != o.end() && it->is_string() ? it->get<std::string>() : std::string(); };
    const auto num = [](const nlohmann::json& o, const char* key) { const auto it = o.find(key); return it != o.end() && it->is_number_integer() ? it->get<int64_t>() : int64_t(0); };
    for (const auto& c : *q) {
        if (!c.is_object()) return false;
        DialogueCriterion d;
        d.kind = str(c, "t");
        d.op = str(c, "op");
        d.value = num(c, "v");
        d.quest = num(c, "q");
        d.quest_query = str(c, "qq");
        d.objective = num(c, "o");
        d.objective_query = str(c, "oq");
        d.variable = str(c, "var");
        d.currency = num(c, "cur");
        d.expression = str(c, "x");
        d.right_variable = str(c, "rv");
        if (const auto it = c.find("items"); it != c.end() && it->is_array()) {
            for (const auto& v : *it) {
                if (v.is_number_integer()) d.items.push_back(v.get<int64_t>());
            }
        }
        if (const auto it = c.find("tags"); it != c.end() && it->is_array()) {
            for (const auto& v : *it) {
                if (v.is_string()) d.tags.push_back(v.get<std::string>());
            }
        }
        out.criteria.push_back(std::move(d));
    }
    return true;
}

/// A condition as the dialogue tables hold it (the JSON text of a requirement object); false when the text does not read.
bool parse_dialogue_requirement(const std::string& text, DialogueRequirement& out) {
    out = DialogueRequirement{};
    if (text.empty()) return true;
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded()) return false;
    return parse_requirement_object(j, out);
}

/// A list of actions ([{"a": "OpenWindow", "w": "Vendor", "vd": <the shop's def>}, {"a": "ActionResponse", "r": "OpenPlayerWarehouse", "sc": 7}]); false when the text does not read.
bool parse_dialogue_actions(const std::string& text, std::vector<DialogueActionRow>& out) {
    out.clear();
    if (text.empty()) return true;
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_array()) return false;
    for (const auto& a : j) {
        if (!a.is_object()) return false;
        DialogueActionRow r;
        if (const auto it = a.find("a"); it != a.end() && it->is_string()) r.action = it->get<std::string>();
        if (const auto it = a.find("w"); it != a.end() && it->is_string()) r.window = it->get<std::string>();
        if (const auto it = a.find("vd"); it != a.end() && it->is_number_integer()) r.vendor = it->get<int64_t>();
        if (const auto it = a.find("r"); it != a.end() && it->is_string()) r.response = it->get<std::string>();
        if (const auto it = a.find("sc"); it != a.end() && it->is_number_integer()) r.access_config = it->get<int64_t>();
        if (const auto it = a.find("q"); it != a.end() && it->is_number_integer()) r.quest = it->get<int64_t>();
        if (const auto it = a.find("o"); it != a.end() && it->is_number_integer()) r.objective = it->get<int64_t>();
        if (const auto it = a.find("rw"); it != a.end() && it->is_array()) {
            for (const auto& v : *it) {
                if (v.is_number_integer()) r.rewards.push_back(v.get<int64_t>());
            }
        }
        // the certification (contentc version 44): "ca" 1 Promote or 2 Demote and "p" the profession
        if (const auto it = a.find("ca"); it != a.end() && it->is_number_integer()) r.certification = static_cast<int>(it->get<int64_t>());
        if (const auto it = a.find("p"); it != a.end() && it->is_number_integer()) r.profession = it->get<int64_t>();
        out.push_back(std::move(r));
    }
    return true;
}

}  // namespace

std::optional<DialogueData> ContentDb::dialogue_data(std::string& error) const {
    DialogueData out;
    const auto failed = [&](const char* table) {
        error = std::string("content.db ") + table + " query failed: " + db_message(db_) + " (the dialogue tables are contentc version 17's: rebuild the file with this checkout's contentc)";
        return std::nullopt;
    };
    const auto unread = [&](const char* table, int64_t guid) {
        error = std::string("content.db ") + table + " row " + std::to_string(guid) + " does not read";
        return std::nullopt;
    };
    {
        Stmt q(db_, "SELECT guid, top_node FROM dialogue_root");
        if (!q.ok()) return failed("dialogue_root");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            if (!column_is_int(q.get(), 0) || !column_is_int(q.get(), 1)) return unread("dialogue_root", 0);
            out.roots[sqlite3_column_int64(q.get(), 0)] = sqlite3_column_int64(q.get(), 1);
        }
        if (step != SQLITE_DONE) return failed("dialogue_root");
    }
    {
        // contentc version 28 adds has_text (the node has words to show); a file of an older version has no such column and every node counts as having words
        Stmt with_text(db_, "SELECT guid, name, node_type, exhaust, quest_guid, on_enter, on_exit, has_text FROM dialogue_node");
        const bool words_known = with_text.ok();
        Stmt without_text(db_, "SELECT guid, name, node_type, exhaust, quest_guid, on_enter, on_exit FROM dialogue_node");
        const Stmt& q = words_known ? with_text : without_text;
        if (!q.ok()) return failed("dialogue_node");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 4)) return unread("dialogue_node", 0);
            DialogueNodeRow n;
            n.guid = sqlite3_column_int64(s, 0);
            n.name = column_text(s, 1);
            n.type = column_text(s, 2);
            n.exhaust = column_text(s, 3);
            n.quest = sqlite3_column_int64(s, 4);
            if (words_known) n.has_text = sqlite3_column_int64(s, 7) != 0;
            if (!parse_dialogue_actions(column_text(s, 5), n.on_enter) || !parse_dialogue_actions(column_text(s, 6), n.on_exit)) return unread("dialogue_node", n.guid);
            out.nodes[n.guid] = std::move(n);
        }
        if (step != SQLITE_DONE) return failed("dialogue_node");
    }
    {
        Stmt q(db_, "SELECT node_guid, idx, next_node, requirement, actions FROM dialogue_choice ORDER BY node_guid, idx");
        if (!q.ok()) return failed("dialogue_choice");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1) || !column_is_int(s, 2)) return unread("dialogue_choice", 0);
            const int64_t node = sqlite3_column_int64(s, 0);
            const auto it = out.nodes.find(node);
            if (it == out.nodes.end()) return unread("dialogue_choice", node);
            if (sqlite3_column_int64(s, 1) != static_cast<int64_t>(it->second.choices.size())) return unread("dialogue_choice", node);   // the indexes run 0, 1, 2 ...
            DialogueChoiceRow c;
            c.next = sqlite3_column_int64(s, 2);
            if (!parse_dialogue_requirement(column_text(s, 3), c.requirement) || !parse_dialogue_actions(column_text(s, 4), c.actions)) return unread("dialogue_choice", node);
            it->second.choices.push_back(std::move(c));
        }
        if (step != SQLITE_DONE) return failed("dialogue_choice");
    }
    {
        Stmt q(db_, "SELECT guid, name, disabled, repeatable, activation FROM dialogue_quest");
        if (!q.ok()) return failed("dialogue_quest");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 2) || !column_is_int(s, 3)) return unread("dialogue_quest", 0);
            DialogueQuestRow r;
            r.guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.disabled = sqlite3_column_int64(s, 2) != 0;
            r.repeatable = sqlite3_column_int64(s, 3) != 0;
            if (!parse_dialogue_requirement(column_text(s, 4), r.activation)) return unread("dialogue_quest", r.guid);
            out.quests[r.guid] = std::move(r);
        }
        if (step != SQLITE_DONE) return failed("dialogue_quest");
    }
    {
        Stmt q(db_, "SELECT source_kind, source_guid, root_guid FROM npc_dialogue");
        if (!q.ok()) return failed("npc_dialogue");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 1) || !column_is_int(s, 2)) return unread("npc_dialogue", 0);
            const std::string kind = column_text(s, 0);
            (kind == "instance" ? out.instance_roots : out.asset_roots)[sqlite3_column_int64(s, 1)] = sqlite3_column_int64(s, 2);
        }
        if (step != SQLITE_DONE) return failed("npc_dialogue");
    }
    return out;
}

namespace {

/// A JSON list of whole numbers ("[1, 2]"); false when the text does not read.
bool parse_guid_list(const std::string& text, std::vector<int64_t>& out) {
    out.clear();
    if (text.empty()) return true;
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_array()) return false;
    for (const auto& v : j) {
        if (!v.is_number_integer()) return false;
        out.push_back(v.get<int64_t>());
    }
    return true;
}

/// A list of quest actions ([{"a": kind, "o": objective, "q": quest, "n": name, "v": value, "c": 1, "r": its condition, "rw": reward table, "it": [[item, quantity]], "t": text, "sp": [sets]}]).
bool parse_quest_actions_json(const nlohmann::json& j, std::vector<QuestAction>& out) {
    out.clear();
    if (!j.is_array()) return false;
    for (const auto& a : j) {
        if (!a.is_object()) return false;
        QuestAction r;
        if (const auto it = a.find("a"); it != a.end() && it->is_string()) r.action = it->get<std::string>();
        if (const auto it = a.find("o"); it != a.end() && it->is_number_integer()) r.objective = it->get<int64_t>();
        if (const auto it = a.find("q"); it != a.end() && it->is_number_integer()) r.quest = it->get<int64_t>();
        if (const auto it = a.find("n"); it != a.end() && it->is_string()) r.variable = it->get<std::string>();
        if (const auto it = a.find("v"); it != a.end() && it->is_number_integer()) r.value = it->get<int64_t>();
        if (const auto it = a.find("c"); it != a.end() && it->is_number_integer()) r.conditional = it->get<int64_t>() != 0;
        if (const auto it = a.find("r"); it != a.end() && !parse_requirement_object(*it, r.rule)) return false;
        if (const auto it = a.find("rw"); it != a.end() && it->is_number_integer()) r.reward_table = it->get<int64_t>();
        if (const auto it = a.find("it"); it != a.end() && it->is_array()) {
            for (const auto& pair : *it) {
                if (!pair.is_array() || pair.size() != 2 || !pair[0].is_number_integer() || !pair[1].is_number_integer()) return false;
                r.items.emplace_back(pair[0].get<int64_t>(), pair[1].get<int64_t>());
            }
        }
        if (const auto it = a.find("t"); it != a.end() && it->is_string()) r.text = it->get<std::string>();
        if (const auto it = a.find("sp"); it != a.end() && it->is_array()) {
            for (const auto& v : *it) {
                if (v.is_number_integer()) r.spawns.push_back(v.get<int64_t>());
            }
        }
        out.push_back(std::move(r));
    }
    return true;
}

/// A quest's start actions (the list above, as text); false when the text does not read.
bool parse_quest_start_actions(const std::string& text, std::vector<QuestStartAction>& out) {
    out.clear();
    if (text.empty()) return true;
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded()) return false;
    return parse_quest_actions_json(j, out);
}

int64_t json_int(const nlohmann::json& o, const char* key) {
    const auto it = o.find(key);
    return it != o.end() && it->is_number_integer() ? it->get<int64_t>() : int64_t(0);
}
double json_num(const nlohmann::json& o, const char* key) {
    const auto it = o.find(key);
    return it != o.end() && it->is_number() ? it->get<double>() : 0.0;
}
bool json_flag(const nlohmann::json& o, const char* key) { return json_int(o, key) != 0; }
std::string json_str(const nlohmann::json& o, const char* key) {
    const auto it = o.find(key);
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
}
bool json_ints(const nlohmann::json& o, const char* key, std::vector<int64_t>& out) {
    out.clear();
    const auto it = o.find(key);
    if (it == o.end()) return true;
    if (!it->is_array()) return false;
    for (const auto& v : *it) {
        if (!v.is_number_integer()) return false;
        out.push_back(v.get<int64_t>());
    }
    return true;
}
bool json_strings(const nlohmann::json& o, const char* key, std::vector<std::string>& out) {
    out.clear();
    const auto it = o.find(key);
    if (it == o.end()) return true;
    if (!it->is_array()) return false;
    for (const auto& v : *it) {
        if (!v.is_string()) return false;
        out.push_back(v.get<std::string>());
    }
    return true;
}
bool json_actions(const nlohmann::json& o, const char* key, std::vector<QuestAction>& out) {
    out.clear();
    const auto it = o.find(key);
    return it == o.end() || parse_quest_actions_json(*it, out);
}

/// The sources of a Dialogue or TurnIn objective ([{"k": kind, "i": instance, "n": node, "x": interactable, "it": item}]).
bool json_sources(const nlohmann::json& o, const char* key, std::vector<QuestSource>& out) {
    out.clear();
    const auto it = o.find(key);
    if (it == o.end()) return true;
    if (!it->is_array()) return false;
    for (const auto& s : *it) {
        if (!s.is_object()) return false;
        QuestSource q;
        q.kind = json_str(s, "k");
        q.instance = json_int(s, "i");
        q.node = json_int(s, "n");
        q.interactable = json_int(s, "x");
        q.item = json_int(s, "it");
        out.push_back(std::move(q));
    }
    return true;
}

/// A quest's detail column: what it does when it completes, fails and every tick, and its timeout.
bool parse_quest_detail(const std::string& text, QuestRow& q) {
    if (text.empty()) return true;
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    if (!json_actions(j, "ok", q.on_success) || !json_actions(j, "fail", q.on_fail) || !json_actions(j, "tick", q.on_tick)) return false;
    q.timeout = json_num(j, "to");
    q.succeed_on_timeout = json_flag(j, "so");
    q.giver_registration = json_int(j, "gr");
    return true;
}

/// A list of places ([{"x", "y", "z", "r", "done", "dt", "hid", "id"}]) as a GoTo objective and a marker override hold them.
bool json_locations(const nlohmann::json& o, const char* key, std::vector<QuestLocation>& out) {
    out.clear();
    const auto it = o.find(key);
    if (it == o.end()) return true;
    if (!it->is_array()) return false;
    for (const auto& l : *it) {
        if (!l.is_object()) return false;
        QuestLocation q;
        q.x = json_num(l, "x");
        q.y = json_num(l, "y");
        q.z = json_num(l, "z");
        q.radius = json_num(l, "r");
        q.completes = json_flag(l, "done");
        q.hidden = json_flag(l, "hid");
        q.display = json_str(l, "dt");
        q.id = json_int(l, "id");
        out.push_back(q);
    }
    return true;
}

/// An objective's detail column (see internal/content/quests.go).
bool parse_objective_detail(const std::string& text, QuestObjectiveRow& o) {
    if (text.empty()) return true;
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    o.show_dialogue = json_flag(j, "sd");
    if (const auto sq = j.find("sq"); sq != j.end()) {   // a SubQuest objective: the quest it starts, how, and whether it waits for it
        if (!sq->is_object()) return false;
        o.sub_quest = json_int(*sq, "q");
        o.sub_kind = json_str(*sq, "t");
        o.sub_wait = json_flag(*sq, "w");
    }
    o.timeout = json_num(j, "to");
    o.succeed_on_timeout = json_flag(j, "so");
    if (const auto it = j.find("ar"); it != j.end() && !parse_requirement_object(*it, o.activation)) return false;
    if (!json_ints(j, "rw", o.rewards)) return false;
    if (const auto on = j.find("on"); on != j.end()) {
        if (!on->is_object() || !json_actions(*on, "start", o.on_start) || !json_actions(*on, "tick", o.on_tick) || !json_actions(*on, "ok", o.on_success) ||
            !json_actions(*on, "fail", o.on_fail)) {
            return false;
        }
    }
    if (const auto qi = j.find("qi"); qi != j.end()) {
        if (!qi->is_array()) return false;
        for (const auto& e : *qi) {
            if (!e.is_object()) return false;
            QuestObjectiveRow::ItemReward r;
            r.table = json_int(e, "t");
            r.tag_query = json_flag(e, "tq");
            if (!json_ints(e, "inst", r.instances) || !json_ints(e, "sets", r.sets)) return false;
            o.item_rewards.push_back(std::move(r));
        }
    }
    if (const auto mk = j.find("mk"); mk != j.end()) {   // map markers (contentc version 30)
        if (!mk->is_object()) return false;
        if (const auto ov = mk->find("ov"); ov != mk->end()) {
            if (!ov->is_object() || !json_locations(*ov, "l", o.override_locations)) return false;
            o.override_markers = true;
        }
        if (!json_ints(*mk, "pt", o.trackers)) return false;
        o.no_dynamic_markers = json_flag(*mk, "nd");
        if (const auto cl = mk->find("cl"); cl != mk->end()) {
            if (!cl->is_object()) return false;
            o.cluster.epsilon = json_num(*cl, "e");
            o.cluster.min_radius = json_num(*cl, "r0");
            o.cluster.max_radius = json_num(*cl, "r1");
            o.cluster.merge = json_num(*cl, "m");
            o.cluster.min_points = static_cast<int>(json_int(*cl, "n"));
            o.cluster.max_clusters = static_cast<int>(json_int(*cl, "c"));
            o.cluster.default_type = json_str(*cl, "d");
            o.cluster.weighted = json_flag(*cl, "w");
        }
    }
    const auto d = j.find("d");
    if (d == j.end()) return true;
    if (!d->is_object()) return false;
    if (!json_ints(*d, "sets", o.kill_sets) || !json_ints(*d, "inst", o.kill_instances)) return false;
    o.advanced = json_flag(*d, "adv");
    o.elite = static_cast<int>(json_int(*d, "elite"));
    o.kill_owner = json_flag(*d, "owner");
    o.use_context = json_flag(*d, "ctx");
    o.tag_query = json_flag(*d, "tq");
    if (!json_sources(*d, "src", o.sources)) return false;
    o.any_source = json_flag(*d, "any");
    if (!json_ints(*d, "comp", o.components) || !json_ints(*d, "actor", o.actors)) return false;
    o.collect_type = json_str(*d, "cty");
    if (!json_ints(*d, "items", o.items) || !json_strings(*d, "tags", o.tags) || !json_strings(*d, "rar", o.rarities)) return false;
    if (!json_locations(*d, "loc", o.locations)) return false;
    o.area_map = json_flag(*d, "area");
    o.crate = json_flag(*d, "crate");
    if (!json_ints(*d, "ct", o.crate_types) || !json_ints(*d, "ci", o.crate_items)) return false;
    o.quest_variable = json_str(*d, "qv");
    o.inc_variable = json_flag(*d, "inc");
    o.notify = json_str(*d, "nt");
    o.recipe = json_int(*d, "recipe");
    if (!json_ints(*d, "ab", o.abilities)) return false;
    o.in_combat = json_flag(*d, "cmb");
    if (!json_strings(*d, "tg", o.ability_tags)) return false;
    if (!json_ints(*d, "gp", o.gather_professions) || !json_ints(*d, "lt", o.leveling_types) || !json_strings(*d, "cf", o.quest_flavors)) return false;   // the Destiny tasks' kinds
    o.retroactive = json_flag(*d, "retro");
    if (const auto gq = d->find("gq"); gq != d->end()) {   // a Kill objective's tag query: {"tok": [...], "tags": [...]}
        if (!gq->is_object()) return false;
        auto q = std::make_shared<TagQuery>();
        if (!json_ints(*gq, "tok", q->tok) || !json_strings(*gq, "tags", q->tags)) return false;
        q->present = q->tok.size() >= 2 && q->tok[1] != 0;
        if (!q->tags.empty()) o.kill_query = std::move(q);   // a query that names no tag is no query: "all tags match" of none is true, so it would count every kill (the objective counts by its instances and sets alone)
    }
    if (const auto rule = d->find("rule"); rule != d->end() && !parse_requirement_object(*rule, o.rule)) return false;
    return true;
}

}  // namespace

std::optional<QuestData> ContentDb::quest_data(std::string& error) const {
    QuestData out;
    const auto failed = [&](const char* table) {
        error = std::string("content.db ") + table + " query failed: " + db_message(db_) + " (the quest tables are contentc version 21's: rebuild the file with this checkout's contentc)";
        return std::nullopt;
    };
    const auto unread = [&](const char* table, int64_t guid) {
        error = std::string("content.db ") + table + " row " + std::to_string(guid) + " does not read";
        return std::nullopt;
    };
    {
        Stmt q(db_, "SELECT guid, name, flavor, locality, level, can_abandon, repeatable, disabled, default_activate, activation, start_actions, rewards, detail FROM quest");
        if (!q.ok()) return failed("quest");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (int c : {0, 4, 5, 6, 7, 8}) {
                if (!column_is_int(s, c)) return unread("quest", 0);
            }
            QuestRow r;
            r.guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.flavor = column_text(s, 2);
            r.locality = column_text(s, 3);
            r.level = static_cast<int>(sqlite3_column_int64(s, 4));
            r.can_abandon = sqlite3_column_int64(s, 5) != 0;
            r.repeatable = sqlite3_column_int64(s, 6) != 0;
            r.disabled = sqlite3_column_int64(s, 7) != 0;
            r.default_activate = sqlite3_column_int64(s, 8) != 0;
            if (!parse_dialogue_requirement(column_text(s, 9), r.activation) || !parse_quest_start_actions(column_text(s, 10), r.start_actions) || !parse_guid_list(column_text(s, 11), r.rewards) ||
                !parse_quest_detail(column_text(s, 12), r)) {
                return unread("quest", r.guid);
            }
            out.by_name[r.name] = r.guid;
            out.quests[r.guid] = std::move(r);
        }
        if (step != SQLITE_DONE) return failed("quest");
    }
    {
        Stmt q(db_, "SELECT quest_guid, idx, guid, name, obj_type, completion_count, default_awake, default_hidden, completes_quest, optional, detail FROM quest_objective ORDER BY quest_guid, idx");
        if (!q.ok()) return failed("quest_objective");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (int c : {0, 1, 2, 5, 6, 7, 8, 9}) {
                if (!column_is_int(s, c)) return unread("quest_objective", 0);
            }
            const auto it = out.quests.find(sqlite3_column_int64(s, 0));
            if (it == out.quests.end()) return unread("quest_objective", sqlite3_column_int64(s, 0));
            QuestObjectiveRow o;
            o.guid = sqlite3_column_int64(s, 2);
            o.name = column_text(s, 3);
            o.type = column_text(s, 4);
            o.count = sqlite3_column_int64(s, 5);
            o.awake = sqlite3_column_int64(s, 6) != 0;
            o.hidden = sqlite3_column_int64(s, 7) != 0;
            o.completes = sqlite3_column_int64(s, 8) != 0;
            o.optional = sqlite3_column_int64(s, 9) != 0;
            if (!parse_objective_detail(column_text(s, 10), o)) return unread("quest_objective", o.guid);
            it->second.objectives.push_back(std::move(o));
        }
        if (step != SQLITE_DONE) return failed("quest_objective");
    }
    {
        Stmt q(db_, "SELECT source_kind, source_guid, quest_guid, dynamic_node FROM npc_offered_quest ORDER BY source_kind, source_guid, idx");
        if (!q.ok()) return failed("npc_offered_quest");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 1) || !column_is_int(s, 2) || !column_is_int(s, 3)) return unread("npc_offered_quest", 0);
            const std::string kind = column_text(s, 0);
            (kind == "instance" ? out.instance_offers : out.asset_offers)[sqlite3_column_int64(s, 1)].push_back({sqlite3_column_int64(s, 2), sqlite3_column_int64(s, 3)});
        }
        if (step != SQLITE_DONE) return failed("npc_offered_quest");
    }
    {
        Stmt q(db_, "SELECT node_guid, quest_guid, on_success, objectives FROM dialogue_accept");
        if (!q.ok()) return failed("dialogue_accept");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1) || !column_is_int(s, 2)) return unread("dialogue_accept", 0);
            QuestAcceptRow r;
            r.node = sqlite3_column_int64(s, 0);
            r.quest = sqlite3_column_int64(s, 1);
            r.on_success = sqlite3_column_int64(s, 2);
            if (!parse_guid_list(column_text(s, 3), r.objectives)) return unread("dialogue_accept", r.node);
            if (r.quest == 0) {   // a Confirmation node (contentc version 27): it offers no quest
                out.confirms[r.node] = r.on_success;
                continue;
            }
            out.accepts[r.node] = std::move(r);
        }
        if (step != SQLITE_DONE) return failed("dialogue_accept");
    }
    {   // quests part 3, slice 2 (contentc version 37): the nodes that take items for a quest; a content.db of an older version has none and no hand-in panel is shown
        Stmt q(db_, "SELECT node_guid, quest_guid, on_success, objectives FROM dialogue_turnin");
        if (q.ok()) {
            int step;
            while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
                sqlite3_stmt* s = q.get();
                if (!column_is_int(s, 0) || !column_is_int(s, 1) || !column_is_int(s, 2)) return unread("dialogue_turnin", 0);
                QuestAcceptRow r;
                r.node = sqlite3_column_int64(s, 0);
                r.quest = sqlite3_column_int64(s, 1);
                r.on_success = sqlite3_column_int64(s, 2);
                if (!parse_guid_list(column_text(s, 3), r.objectives)) return unread("dialogue_turnin", r.node);
                if (r.quest == 0) continue;   // a TurnIn node of no quest has nothing to take items for
                out.turn_ins[r.node] = std::move(r);
            }
            if (step != SQLITE_DONE) return failed("dialogue_turnin");
        }
    }
    {   // the Destiny window's tracks (contentc's destiny_track): a content.db built before it has none and the window shows no track
        Stmt q(db_, "SELECT track_quest, quest_guid, skill_tree, milestones FROM destiny_track ORDER BY ord");
        if (q.ok()) {
            int step;
            while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
                sqlite3_stmt* s = q.get();
                if (!column_is_int(s, 0) || !column_is_int(s, 1) || !column_is_int(s, 2)) return unread("destiny_track", 0);
                DestinyTrackRow r;
                r.track_quest = sqlite3_column_int64(s, 0);
                r.quest = sqlite3_column_int64(s, 1);
                r.skill_tree = sqlite3_column_int64(s, 2);
                if (!parse_guid_list(column_text(s, 3), r.milestones)) return unread("destiny_track", r.track_quest);
                out.destiny_tracks.push_back(std::move(r));
            }
            if (step != SQLITE_DONE) return failed("destiny_track");
        }
    }
    {
        Stmt q(db_, "SELECT zoi_guid, quest_guid FROM zoi_quest ORDER BY zoi_guid, idx");
        if (!q.ok()) return failed("zoi_quest");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) return unread("zoi_quest", 0);
            out.zoi_quests[sqlite3_column_int64(s, 0)].push_back(sqlite3_column_int64(s, 1));
        }
        if (step != SQLITE_DONE) return failed("zoi_quest");
    }
    {
        Stmt q(db_, "SELECT item_guid, quest_guid, kind FROM item_quest ORDER BY item_guid, quest_guid, kind");
        if (!q.ok()) return failed("item_quest");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) return unread("item_quest", 0);
            out.item_quests[sqlite3_column_int64(s, 0)].push_back({sqlite3_column_int64(s, 1), column_text(s, 2)});
        }
        if (step != SQLITE_DONE) return failed("item_quest");
    }
    {
        Stmt q(db_, "SELECT item_guid, crate_guid FROM item_crate");
        if (!q.ok()) return failed("item_crate");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) return unread("item_crate", 0);
            out.item_crate[sqlite3_column_int64(s, 0)] = sqlite3_column_int64(s, 1);
        }
        if (step != SQLITE_DONE) return failed("item_crate");
    }
    {   // quests from items: the quest the use of each OfferQuest item offers; a content.db built before the table has none, and the use of such an item is refused as it was
        Stmt q(db_, "SELECT item_guid, quest_guid FROM item_offered_quest");
        if (q.ok()) {
            int step;
            while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
                sqlite3_stmt* s = q.get();
                if (!column_is_int(s, 0) || !column_is_int(s, 1)) return unread("item_offered_quest", 0);
                out.item_offers[sqlite3_column_int64(s, 0)] = sqlite3_column_int64(s, 1);
            }
            if (step != SQLITE_DONE) return failed("item_offered_quest");
        }
    }
    {
        Stmt q(db_, "SELECT set_guid, instance_guid FROM quest_kill_set ORDER BY instance_guid, set_guid");
        if (!q.ok()) return failed("quest_kill_set");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) return unread("quest_kill_set", 0);
            out.kill_sets[sqlite3_column_int64(s, 1)].push_back(sqlite3_column_int64(s, 0));
        }
        if (step != SQLITE_DONE) return failed("quest_kill_set");
    }
    {
        Stmt q(db_, "SELECT icd_guid, attune_guid FROM shrine_icd ORDER BY attune_guid, icd_guid");
        if (!q.ok()) return failed("shrine_icd");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) return unread("shrine_icd", 0);
            out.shrine_icds[sqlite3_column_int64(s, 1)].push_back(sqlite3_column_int64(s, 0));
        }
        if (step != SQLITE_DONE) return failed("shrine_icd");
    }
    return out;
}

std::optional<int64_t> ContentDb::item_crate_record(int64_t item_guid, std::string& error) const {
    error.clear();
    if (!db_ || item_guid <= 0) return std::nullopt;
    {
        Stmt check(db_, "SELECT 1 FROM sqlite_master WHERE type='table' AND name='item_crate'");
        if (!check.ok()) {
            error = "content.db item_crate check failed: " + db_message(db_);
            return std::nullopt;
        }
        if (sqlite3_step(check.get()) != SQLITE_ROW) return std::nullopt;
    }
    Stmt q(db_, "SELECT crate_guid FROM item_crate WHERE item_guid = ?1");
    if (!q.ok()) {
        error = "content.db item_crate query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_bind_int64(q.get(), 1, item_guid);
    const int step = sqlite3_step(q.get());
    if (step == SQLITE_ROW) {
        if (!column_is_int(q.get(), 0)) {
            error = "content.db item_crate.crate_guid is not an integer";
            return std::nullopt;
        }
        return sqlite3_column_int64(q.get(), 0);
    }
    if (step != SQLITE_DONE) error = "content.db item_crate query failed: " + db_message(db_);
    return std::nullopt;
}

namespace {

int64_t json_id_guid(const nlohmann::json& obj, const char* key) {
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_object()) return 0;
    const auto g = it->find("Guid");
    if (g == it->end() || !g->is_number_integer()) return 0;
    return g->get<int64_t>();
}

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

std::string trim_ascii(std::string_view s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return std::string(s.substr(b, e - b));
}

std::string format_record_material_filter(const nlohmann::json& obj) {
    const auto it = obj.find("MaterialFilter");
    if (it == obj.end() || !it->is_object()) return {};
    std::string auto_desc;
    if (const auto d = it->find("AutoDescription"); d != it->end() && d->is_string()) {
        auto_desc = trim_ascii(d->get<std::string>());
    }
    std::vector<std::string> tags;
    if (const auto td = it->find("TagDictionary"); td != it->end() && td->is_array()) {
        for (const auto& entry : *td) {
            if (entry.is_object()) {
                if (const auto tn = entry.find("TagName"); tn != entry.end() && tn->is_string() && !tn->get<std::string>().empty()) {
                    tags.push_back(tn->get<std::string>());
                }
            } else if (entry.is_string() && !entry.get<std::string>().empty()) {
                tags.push_back(entry.get<std::string>());
            }
        }
    }
    if (!tags.empty()) {
        const std::string lower = to_lower_ascii(auto_desc);
        if (auto_desc.empty() || (lower.rfind("any(", 0) == 0 && !lower.empty() && lower.back() == ')')) {
            std::string joined = "ANY(";
            for (size_t i = 0; i < tags.size(); ++i) {
                if (i > 0) joined += ", ";
                joined += tags[i];
            }
            joined += ")";
            return joined;
        }
    }
    return auto_desc;
}

bool tag_matches_prefix(const std::string& item_tag_lower, const std::string& filter_tag_lower) {
    if (filter_tag_lower.empty()) return false;
    if (item_tag_lower == filter_tag_lower) return true;
    return item_tag_lower.size() > filter_tag_lower.size() &&
           item_tag_lower.compare(0, filter_tag_lower.size(), filter_tag_lower) == 0 &&
           item_tag_lower[filter_tag_lower.size()] == '.';
}

}  // namespace

std::optional<ContentDb::CrateRecordDef> ContentDb::crate_record(int64_t crate_guid, std::string& error) const {
    error.clear();
    if (!db_ || crate_guid <= 0) return std::nullopt;
    bool has_table = false;
    {
        Stmt check(db_, "SELECT 1 FROM sqlite_master WHERE type='table' AND name='crate_record'");
        if (!check.ok()) {
            error = "content.db crate_record check failed: " + db_message(db_);
            return std::nullopt;
        }
        has_table = (sqlite3_step(check.get()) == SQLITE_ROW);
    }
    if (has_table) {
        Stmt q(db_, "SELECT name, width, height, material_filter FROM crate_record WHERE guid = ?1");
        if (!q.ok()) {
            error = "content.db crate_record query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, crate_guid);
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_ROW) {
            if (!column_is_int(q.get(), 1) || !column_is_int(q.get(), 2)) {
                error = "content.db crate_record dimensions are not integers";
                return std::nullopt;
            }
            CrateRecordDef def;
            def.guid = crate_guid;
            def.name = column_text(q.get(), 0);
            def.width = static_cast<int32_t>(sqlite3_column_int64(q.get(), 1));
            def.height = static_cast<int32_t>(sqlite3_column_int64(q.get(), 2));
            def.material_filter = column_text(q.get(), 3);
            return def;
        }
        if (step != SQLITE_DONE) error = "content.db crate_record query failed: " + db_message(db_);
        return std::nullopt;
    }
    // Fallback for pre-rebuild content.db files: decode CrateRecordBase directly from `record`.
    Stmt q(db_, "SELECT name, data FROM record WHERE schema = 'CrateRecordBase' AND guid = ?1");
    if (!q.ok()) return std::nullopt;
    sqlite3_bind_int64(q.get(), 1, crate_guid);
    if (sqlite3_step(q.get()) != SQLITE_ROW) return std::nullopt;
    const auto j = decode_record_json(q.get(), 1);
    if (!j) return std::nullopt;
    const auto w = j->find("InventoryWidth");
    const auto h = j->find("InventoryHeight");
    if (w == j->end() || h == j->end() || !w->is_number_integer() || !h->is_number_integer()) return std::nullopt;
    CrateRecordDef def;
    def.guid = crate_guid;
    def.name = column_text(q.get(), 0);
    def.width = static_cast<int32_t>(w->get<int64_t>());
    def.height = static_cast<int32_t>(h->get<int64_t>());
    def.material_filter = format_record_material_filter(*j);
    return def;
}

std::optional<ContentDb::ItemCrateMeta> ContentDb::item_crate_meta(int64_t item_guid, std::string& error) const {
    error.clear();
    if (!db_ || item_guid <= 0) return std::nullopt;
    bool has_table = false;
    {
        Stmt check(db_, "SELECT 1 FROM sqlite_master WHERE type='table' AND name='item_crate_meta'");
        if (!check.ok()) {
            error = "content.db item_crate_meta check failed: " + db_message(db_);
            return std::nullopt;
        }
        has_table = (sqlite3_step(check.get()) == SQLITE_ROW);
    }
    if (has_table) {
        Stmt q(db_, "SELECT crate_guid, packed_crate_guid, cargo_loot_table_guid, is_personal FROM item_crate_meta WHERE item_guid = ?1");
        if (!q.ok()) {
            error = "content.db item_crate_meta query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, item_guid);
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_ROW) {
            if (!column_is_int(q.get(), 0) || !column_is_int(q.get(), 1) || !column_is_int(q.get(), 2) || !column_is_int(q.get(), 3)) {
                error = "content.db item_crate_meta columns are not integers";
                return std::nullopt;
            }
            ItemCrateMeta m;
            m.item_guid = item_guid;
            m.crate_guid = sqlite3_column_int64(q.get(), 0);
            m.packed_crate_guid = sqlite3_column_int64(q.get(), 1);
            m.cargo_loot_table_guid = sqlite3_column_int64(q.get(), 2);
            m.is_personal = sqlite3_column_int64(q.get(), 3) != 0;
            return m;
        }
        if (step != SQLITE_DONE) error = "content.db item_crate_meta query failed: " + db_message(db_);
        return std::nullopt;
    }
    // Fallback for pre-rebuild content.db files: decode ItemRecordBase directly from `record`.
    Stmt q(db_, kItemRecordDataSql);
    if (!q.ok()) return std::nullopt;
    sqlite3_bind_int64(q.get(), 1, item_guid);
    if (sqlite3_step(q.get()) != SQLITE_ROW) return std::nullopt;
    const auto j = decode_record_json(q.get(), 0);
    if (!j) return std::nullopt;
    const int64_t crate_guid = json_id_guid(*j, "CrateId");
    const int64_t packed_crate_guid = json_id_guid(*j, "PackedCrateId");
    const int64_t cargo_loot_guid = json_id_guid(*j, "CargoLootTableId");
    bool has_personal_tag = false;
    if (const auto gt = j->find("GameplayTags"); gt != j->end() && gt->is_array()) {
        for (const auto& t : *gt) {
            if (t.is_string() && to_lower_ascii(t.get<std::string>()) == "item.crate.personal") {
                has_personal_tag = true;
                break;
            }
        }
    }
    if (crate_guid == 0 && packed_crate_guid == 0 && cargo_loot_guid == 0 && !has_personal_tag) return std::nullopt;
    ItemCrateMeta m;
    m.item_guid = item_guid;
    m.crate_guid = crate_guid;
    m.packed_crate_guid = packed_crate_guid;
    m.cargo_loot_table_guid = cargo_loot_guid;
    m.is_personal = has_personal_tag || (crate_guid == 0 && packed_crate_guid != 0);
    return m;
}

bool ContentDb::item_matches_material_filter(int64_t item_guid, const std::string& material_filter, std::string& error) const {
    error.clear();
    if (!db_ || item_guid <= 0) return false;
    const std::string trimmed = trim_ascii(material_filter);
    if (trimmed.empty()) return true;

    std::string inner = trimmed;
    const std::string lower = to_lower_ascii(trimmed);
    if (lower.rfind("any(", 0) == 0 && lower.back() == ')') {
        inner = trimmed.substr(4, trimmed.size() - 5);
    }
    std::vector<std::string> allowed;
    size_t pos = 0;
    while (pos <= inner.size()) {
        const size_t comma = inner.find(',', pos);
        const std::string tok = to_lower_ascii(trim_ascii(
            comma == std::string::npos ? std::string_view(inner).substr(pos) : std::string_view(inner).substr(pos, comma - pos)));
        if (!tok.empty()) allowed.push_back(tok);
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    if (allowed.empty()) return true;

    Stmt q(db_, kItemTagSql);
    if (!q.ok()) {
        error = "content.db item_tag query failed: " + db_message(db_);
        return false;
    }
    sqlite3_bind_int64(q.get(), 1, item_guid);
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        const std::string tag_lower = to_lower_ascii(column_text(q.get(), 0));
        for (const std::string& f : allowed) {
            if (tag_matches_prefix(tag_lower, f)) return true;
        }
    }
    if (step != SQLITE_DONE) error = "content.db item_tag query failed: " + db_message(db_);
    return false;
}

namespace {

std::vector<int64_t> json_ids(const std::string& text) {
    std::vector<int64_t> out;
    const auto j = nlohmann::json::parse(text, nullptr, false);
    if (!j.is_array()) return out;
    for (const auto& e : j) {
        if (e.is_number_integer()) out.push_back(e.get<int64_t>());
    }
    return out;
}

}  // namespace

std::optional<ObjectData> ContentDb::object_data(std::string& error) const {
    ObjectData out;
    const auto failed = [&](const char* table) {
        error = std::string("content.db ") + table + " query failed: " + db_message(db_) + " (the quest objects are contentc version 36's: rebuild the file with this checkout's contentc)";
        return std::nullopt;
    };
    {
        Stmt q(db_, "SELECT icd_guid, name, radius, tolerance, discovery, require_los, requirement, pid_guid, channel, busy, allow_combat, single_use, delete_done, delete_delay, anim, grants, reward_table, "
                    "complete_objs, reveal_objs FROM interactable");
        if (!q.ok()) return failed("interactable");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            InteractableRow r;
            const int64_t guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.radius = sqlite3_column_double(s, 2);
            r.tolerance = sqlite3_column_double(s, 3);
            r.discovery = sqlite3_column_double(s, 4);
            r.require_los = sqlite3_column_int(s, 5) != 0;
            const std::string requirement = column_text(s, 6);
            if (!requirement.empty()) {
                const auto j = nlohmann::json::parse(requirement, nullptr, false);
                if (j.is_discarded() || !parse_requirement_object(j, r.requirement)) {
                    error = "content.db interactable " + std::to_string(guid) + ": the rule of its prompt does not read";
                    return std::nullopt;
                }
            }
            r.pid = sqlite3_column_int64(s, 7);
            r.channel = sqlite3_column_double(s, 8);
            r.busy = sqlite3_column_double(s, 9);
            r.allow_combat = sqlite3_column_int(s, 10) != 0;
            r.single_use = sqlite3_column_int(s, 11) != 0;
            r.delete_done = sqlite3_column_int(s, 12) != 0;
            r.delete_delay = sqlite3_column_double(s, 13);
            r.anim = column_text(s, 14);
            const auto grants = nlohmann::json::parse(column_text(s, 15), nullptr, false);
            if (grants.is_array()) {
                for (const auto& g : grants) {
                    if (g.is_array() && g.size() == 2 && g[0].is_number_integer() && g[1].is_number_integer()) r.grants.emplace_back(g[0].get<int64_t>(), g[1].get<int64_t>());
                }
            }
            r.reward_table = sqlite3_column_int64(s, 16);
            r.complete_objs = json_ids(column_text(s, 17));
            r.reveal_objs = json_ids(column_text(s, 18));
            out.interactables.emplace(guid, std::move(r));
        }
        if (step != SQLITE_DONE) return failed("interactable");
    }
    {
        Stmt q(db_, "SELECT iad_guid, despawn_delay, despawn_final FROM interactable_actor_def");
        if (!q.ok()) return failed("interactable_actor_def");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            ActorDefRow r;
            r.despawn_delay = sqlite3_column_double(s, 1);
            r.despawn_final = sqlite3_column_int(s, 2) != 0;
            out.actor_defs.emplace(sqlite3_column_int64(s, 0), r);
        }
        if (step != SQLITE_DONE) return failed("interactable_actor_def");
    }
    {
        Stmt q(db_, "SELECT instance_guid, iad_guid FROM instance_iad");
        if (!q.ok()) return failed("instance_iad");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) out.instance_iad[sqlite3_column_int64(q.get(), 0)] = sqlite3_column_int64(q.get(), 1);
        if (step != SQLITE_DONE) return failed("instance_iad");
    }
    {
        Stmt q(db_, "SELECT item_guid, major FROM quest_item");
        if (!q.ok()) return failed("quest_item");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) out.quest_items[sqlite3_column_int64(q.get(), 0)] = sqlite3_column_int(q.get(), 1) != 0;
        if (step != SQLITE_DONE) return failed("quest_item");
    }
    {
        Stmt q(db_, "SELECT item_guid, table_guid FROM item_box");
        if (!q.ok()) return failed("item_box");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) out.item_boxes[sqlite3_column_int64(q.get(), 0)] = sqlite3_column_int64(q.get(), 1);
        if (step != SQLITE_DONE) return failed("item_box");
    }
    {
        Stmt q(db_, "SELECT item_guid, table_guid FROM item_reward_selection");
        if (!q.ok()) return failed("item_reward_selection");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) out.item_reward_selections[sqlite3_column_int64(q.get(), 0)] = sqlite3_column_int64(q.get(), 1);
        if (step != SQLITE_DONE) return failed("item_reward_selection");
    }
    return out;
}

ContentDb::ChestTable ContentDb::chest_table(int64_t item, std::string& error) const {
    {
        Stmt q(db_, "SELECT table_guid FROM item_reward_selection WHERE item_guid = ?1");
        if (!q.ok()) {
            error = "content.db item_reward_selection query failed: " + db_message(db_) +
                    " (the chest selectors are contentc version 43's: rebuild the file with this checkout's contentc)";
            return {};
        }
        sqlite3_bind_int64(q.get(), 1, item);
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_ROW) return {ChestKind::Selector, sqlite3_column_int64(q.get(), 0)};
        if (step != SQLITE_DONE) {
            error = "content.db item_reward_selection query failed: " + db_message(db_);
            return {};
        }
    }
    {
        Stmt q(db_, "SELECT table_guid FROM item_box WHERE item_guid = ?1");
        if (!q.ok()) {
            error = "content.db item_box query failed: " + db_message(db_);
            return {};
        }
        sqlite3_bind_int64(q.get(), 1, item);
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_ROW) return {ChestKind::Random, sqlite3_column_int64(q.get(), 0)};
        if (step != SQLITE_DONE) {
            error = "content.db item_box query failed: " + db_message(db_);
            return {};
        }
    }
    return {};
}

std::vector<int64_t> ContentDb::items_named(const std::string& name, std::string& error) const {
    std::vector<int64_t> out;
    Stmt q(db_, "SELECT guid FROM item WHERE name = ?1 COLLATE NOCASE ORDER BY guid LIMIT 8");
    if (!q.ok()) {
        error = "content.db item query failed: " + db_message(db_);
        return out;
    }
    sqlite3_bind_text(q.get(), 1, name.c_str(), static_cast<int>(name.size()), SQLITE_TRANSIENT);
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) out.push_back(sqlite3_column_int64(q.get(), 0));
    if (step != SQLITE_DONE) error = "content.db item query failed: " + db_message(db_);
    return out;
}

std::vector<std::string> ContentDb::bad_words(bool& present, std::string& error) const {
    std::vector<std::string> out;
    present = false;
    {
        Stmt probe(db_, "SELECT name FROM sqlite_master WHERE type = 'table' AND name = 'bad_word'");
        if (!probe.ok()) {
            error = "content.db bad_word query failed: " + db_message(db_);
            return out;
        }
        if (sqlite3_step(probe.get()) != SQLITE_ROW) return out;   // a file older than contentc version 52
    }
    present = true;
    Stmt q(db_, "SELECT word FROM bad_word ORDER BY ord");
    if (!q.ok()) {
        error = "content.db bad_word query failed: " + db_message(db_);
        return out;
    }
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        if (!column_is_text(q.get(), 0)) {
            error = "content.db bad_word has a row whose word is no text";
            out.clear();
            return out;
        }
        out.push_back(column_text(q.get(), 0));
    }
    if (step != SQLITE_DONE) {
        error = "content.db bad_word query failed: " + db_message(db_);
        out.clear();
    }
    return out;
}

std::vector<PoiRow> ContentDb::poi_rewards(bool& present, std::string& error) const {
    std::vector<PoiRow> out;
    present = false;
    {
        Stmt probe(db_, "SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND name IN ('poi', 'poi_reward')");
        if (!probe.ok() || sqlite3_step(probe.get()) != SQLITE_ROW) {
            error = "content.db poi query failed: " + db_message(db_);
            return out;
        }
        if (sqlite3_column_int(probe.get(), 0) != 2) return out;   // a file built before the points of interest
    }
    present = true;
    Stmt q(db_, "SELECT p.guid, p.name, p.min_x, p.min_y, p.min_z, p.max_x, p.max_y, p.max_z, p.has_extents, r.ord, r.inclusion, r.reward_table "
                "FROM poi p JOIN poi_reward r ON r.poi_guid = p.guid ORDER BY p.guid, r.ord");
    if (!q.ok()) {
        error = "content.db poi query failed: " + db_message(db_);
        return out;
    }
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        const int64_t guid = sqlite3_column_int64(q.get(), 0);
        if (out.empty() || out.back().guid != guid) {
            PoiRow p;
            p.guid = guid;
            p.name = column_text(q.get(), 1);
            for (int i = 0; i < 3; ++i) {
                p.lo[i] = sqlite3_column_double(q.get(), 2 + i);
                p.hi[i] = sqlite3_column_double(q.get(), 5 + i);
            }
            p.has_extents = sqlite3_column_int(q.get(), 8) != 0;
            out.push_back(std::move(p));
        }
        if (!column_is_text(q.get(), 10)) {
            error = "content.db poi_reward has a row whose inclusion is no text";
            out.clear();
            return out;
        }
        PoiRewardRow r;
        r.ord = sqlite3_column_int(q.get(), 9);
        r.inclusion = column_text(q.get(), 10);
        r.reward_table = sqlite3_column_int64(q.get(), 11);
        out.back().rewards.push_back(std::move(r));
    }
    if (step != SQLITE_DONE) {
        error = "content.db poi query failed: " + db_message(db_);
        out.clear();
    }
    return out;
}

std::vector<ZoiRewardRow> ContentDb::zoi_rewards(bool& present, std::string& error) const {
    std::vector<ZoiRewardRow> out;
    present = false;
    {
        Stmt probe(db_, "SELECT name FROM sqlite_master WHERE type = 'table' AND name = 'zoi_reward'");
        if (!probe.ok()) {
            error = "content.db zoi_reward query failed: " + db_message(db_);
            return out;
        }
        if (sqlite3_step(probe.get()) != SQLITE_ROW) return out;   // a file built before the zones of influence' reward tables
    }
    present = true;
    Stmt q(db_, "SELECT zoi_guid, zoi_name, ord, inclusion, reward_table FROM zoi_reward ORDER BY zoi_guid, ord");
    if (!q.ok()) {
        error = "content.db zoi_reward query failed: " + db_message(db_);
        return out;
    }
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        if (!column_is_text(q.get(), 1) || !column_is_text(q.get(), 3)) {
            error = "content.db zoi_reward has a row whose name or inclusion is no text";
            out.clear();
            return out;
        }
        const int64_t guid = sqlite3_column_int64(q.get(), 0);
        if (out.empty() || out.back().zoi_guid != guid) {
            ZoiRewardRow z;
            z.zoi_guid = guid;
            z.zoi_name = column_text(q.get(), 1);
            out.push_back(std::move(z));
        }
        ZoiRewardEntry e;
        e.ord = sqlite3_column_int(q.get(), 2);
        e.inclusion = column_text(q.get(), 3);
        e.reward_table = sqlite3_column_int64(q.get(), 4);
        out.back().entries.push_back(std::move(e));
    }
    if (step != SQLITE_DONE) {
        error = "content.db zoi_reward query failed: " + db_message(db_);
        out.clear();
    }
    return out;
}

std::vector<ContentDb::ItemListRow> ContentDb::list_items(const std::string& filter, size_t limit, size_t offset, size_t& total, std::string& error) const {
    std::vector<ItemListRow> out;
    total = 0;
    // the filter is a plain text: its LIKE wildcards are escaped
    std::string pattern = "%";
    for (const char c : filter) {
        if (c == '%' || c == '_' || c == '\\') pattern.push_back('\\');
        pattern.push_back(c);
    }
    pattern += "%";
    // a file older than contentc version 16 has no display_name column: it is searched and shown by the record's name
    bool with_display = true;
    {
        Stmt probe(db_, "SELECT display_name FROM item LIMIT 1");
        with_display = probe.ok();
    }
    const char* where = with_display ? "(name LIKE ?1 ESCAPE '\\' OR display_name LIKE ?1 ESCAPE '\\' OR CAST(guid AS TEXT) LIKE ?1 ESCAPE '\\')" : "(name LIKE ?1 ESCAPE '\\' OR CAST(guid AS TEXT) LIKE ?1 ESCAPE '\\')";
    {
        Stmt q(db_, (std::string("SELECT COUNT(*) FROM item WHERE ") + where).c_str());
        if (!q.ok()) {
            error = "content.db item query failed: " + db_message(db_);
            return out;
        }
        sqlite3_bind_text(q.get(), 1, pattern.c_str(), static_cast<int>(pattern.size()), SQLITE_TRANSIENT);
        if (sqlite3_step(q.get()) == SQLITE_ROW) total = static_cast<size_t>(sqlite3_column_int64(q.get(), 0));
    }
    const std::string select = with_display ? "SELECT guid, name, display_name FROM item WHERE " : "SELECT guid, name, '' FROM item WHERE ";
    const std::string order = with_display ? " ORDER BY LOWER(CASE WHEN display_name IS NULL OR display_name = '' THEN name ELSE display_name END), guid LIMIT ?2 OFFSET ?3" : " ORDER BY LOWER(name), guid LIMIT ?2 OFFSET ?3";
    Stmt q(db_, (select + where + order).c_str());
    if (!q.ok()) {
        error = "content.db item query failed: " + db_message(db_);
        return out;
    }
    sqlite3_bind_text(q.get(), 1, pattern.c_str(), static_cast<int>(pattern.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(q.get(), 2, static_cast<int64_t>(limit));
    sqlite3_bind_int64(q.get(), 3, static_cast<int64_t>(offset));
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) out.push_back({sqlite3_column_int64(q.get(), 0), column_text(q.get(), 1), column_text(q.get(), 2)});
    if (step != SQLITE_DONE) error = "content.db item query failed: " + db_message(db_);
    return out;
}

std::optional<CraftStationData> ContentDb::craft_station_data(std::string& error) const {
    CraftStationData out;
    const auto failed = [&](const char* table) {
        error = std::string("content.db ") + table + " query failed: " + db_message(db_) + " (the crafting tables are contentc version 20's: rebuild the file with this checkout's contentc)";
        return std::nullopt;
    };
    {
        Stmt q(db_, "SELECT guid, name, display_name, kind, max_tier, queue_size, simultaneous, individual, tax_tag, recipe_set_guid FROM craft_station_def");
        if (!q.ok()) return failed("craft_station_def");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 4) || !column_is_int(s, 5) || !column_is_int(s, 6) || !column_is_int(s, 9)) {
                error = "content.db craft_station_def has a column of the wrong storage class";
                return std::nullopt;
            }
            CraftStationDef d;
            d.guid = sqlite3_column_int64(s, 0);
            d.name = column_text(s, 1);
            d.display_name = column_text(s, 2);
            d.processing = column_text(s, 3) == "Processing";
            d.max_tier = static_cast<int>(sqlite3_column_int64(s, 4));
            d.queue_size = static_cast<int>(sqlite3_column_int64(s, 5));
            d.simultaneous = static_cast<int>(sqlite3_column_int64(s, 6));
            d.individual = sqlite3_column_int64(s, 7) != 0;
            d.tax_tag = column_text(s, 8);
            d.recipe_set = sqlite3_column_int64(s, 9);
            out.by_name[d.name] = d.guid;
            out.defs[d.guid] = std::move(d);
        }
        if (step != SQLITE_DONE) return failed("craft_station_def");
    }
    {
        Stmt q(db_, "SELECT asset_guid, def_guid FROM craft_station_asset");
        if (!q.ok()) return failed("craft_station_asset");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) {
                error = "content.db craft_station_asset has a column of the wrong storage class";
                return std::nullopt;
            }
            out.asset_defs[sqlite3_column_int64(s, 0)] = sqlite3_column_int64(s, 1);
        }
        if (step != SQLITE_DONE) return failed("craft_station_asset");
    }
    return out;
}

std::optional<RespawnData> ContentDb::respawn_data(std::string& error) const {
    RespawnData out;
    const auto failed = [&](const char* table) {
        error = std::string("content.db ") + table + " query failed: " + db_message(db_) + " (the respawn tables are contentc version 23's: rebuild the file with this checkout's contentc)";
        return std::nullopt;
    };
    {
        Stmt q(db_, "SELECT guid, name, idx, x, y, z, radius, descriptor, level_name FROM attune_point");
        if (!q.ok()) return failed("attune_point");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 2)) {
                error = "content.db attune_point has a column of the wrong storage class";
                return std::nullopt;
            }
            AttunePoint p;
            p.guid = sqlite3_column_int64(s, 0);
            p.name = column_text(s, 1);
            p.number = static_cast<int>(sqlite3_column_int64(s, 2));
            p.x = sqlite3_column_double(s, 3);
            p.y = sqlite3_column_double(s, 4);
            p.z = sqlite3_column_double(s, 5);
            p.radius = sqlite3_column_double(s, 6);
            p.descriptor = column_text(s, 7);
            p.level_name = column_text(s, 8);
            out.places[p.guid] = std::move(p);
        }
        if (step != SQLITE_DONE) return failed("attune_point");
    }
    {
        Stmt q(db_, "SELECT guid, name, kind, attune_guid, box_x, box_y, box_z, exclusion, max_range, descriptor FROM respawn_point");
        if (!q.ok()) return failed("respawn_point");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 2) || !column_is_int(s, 3)) {
                error = "content.db respawn_point has a column of the wrong storage class";
                return std::nullopt;
            }
            RespawnDef d;
            d.guid = sqlite3_column_int64(s, 0);
            d.name = column_text(s, 1);
            d.kind = static_cast<int>(sqlite3_column_int64(s, 2));
            d.attune = sqlite3_column_int64(s, 3);
            d.box_x = sqlite3_column_double(s, 4);
            d.box_y = sqlite3_column_double(s, 5);
            d.box_z = sqlite3_column_double(s, 6);
            d.exclusion = sqlite3_column_double(s, 7);
            d.max_range = sqlite3_column_double(s, 8);
            d.descriptor = column_text(s, 9);
            out.respawns[d.guid] = std::move(d);
        }
        if (step != SQLITE_DONE) return failed("respawn_point");
    }
    {
        Stmt q(db_, "SELECT instance_guid, respawn_guid FROM npc_instance_respawn");
        if (!q.ok()) return failed("npc_instance_respawn");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) {
                error = "content.db npc_instance_respawn has a column of the wrong storage class";
                return std::nullopt;
            }
            out.instance_respawn[sqlite3_column_int64(s, 0)] = sqlite3_column_int64(s, 1);
        }
        if (step != SQLITE_DONE) return failed("npc_instance_respawn");
    }
    return out;
}

namespace {

/// The formula guids an experience reward's text names: every `$#<type>:<guid>$` of "EvalFormula($#4547065559311335368:6064632384103186687$) * EvalFormula(...)", in order.
std::vector<int64_t> formula_guids_of(const std::string& text) {
    std::vector<int64_t> out;
    for (size_t at = text.find("$#"); at != std::string::npos; at = text.find("$#", at + 2)) {
        const size_t colon = text.find(':', at);
        const size_t end = text.find('$', at + 2);
        if (colon == std::string::npos || end == std::string::npos || colon > end) continue;
        out.push_back(std::atoll(text.substr(colon + 1, end - colon - 1).c_str()));
    }
    return out;
}

/// What the reader knows of an experience formula by its name.
XpRule profession_rule_named(const std::string& name) {
    if (name == "Artisanship_Processing_BaseXP") return XpRule::Processing;
    if (name == "Artisanship_Processing_BaseXP_AnimalHusbandry") return XpRule::AnimalHusbandry;
    if (name == "Artisanship_Crafting_BaseXP") return XpRule::Crafting;
    return XpRule::Unknown;
}
XpRule adventuring_rule_named(const std::string& name) {
    if (name == "Adventuring_Processing_BaseXP") return XpRule::Processing;
    if (name == "Adventuring_Crafting_BaseXP") return XpRule::Crafting;
    return XpRule::Unknown;
}

bool all_digits(const std::string& s) { return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; }); }

/// Reads the reward table `guid` and the sub-tables it reaches into `out` (depth bounded, a table once).
void read_craft_reward(const std::map<int64_t, std::string>& bodies, int64_t guid, CraftReward& out, std::vector<int64_t>& seen, const std::function<std::string(int64_t)>& formula_name) {
    if (seen.size() >= 16 || std::find(seen.begin(), seen.end(), guid) != seen.end()) return;
    seen.push_back(guid);
    const auto body = bodies.find(guid);
    if (body == bodies.end()) return;
    const nlohmann::json j = nlohmann::json::parse(body->second, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        ++out.unread;
        return;
    }
    const auto containers = j.find("RewardDefContainers");
    if (containers != j.end() && containers->is_array()) {
        for (const nlohmann::json& c : *containers) {
            if (!c.is_object()) continue;
            if (str_of(c, "GrantMethod") != "ERewardGrantMethod::Always") {
                ++out.unread;
                continue;
            }
            CraftRewardContainer box;
            const std::string algorithm = str_of(c, "SelectionAlgorithm");
            if (algorithm == "ERewardSelectionAlgorithm::PureRandom") box.pick = CraftRewardContainer::Pick::PureRandom;
            else if (algorithm == "ERewardSelectionAlgorithm::PerElementWeightedRandom") box.pick = CraftRewardContainer::Pick::WeightedRandom;
            else if (algorithm != "ERewardSelectionAlgorithm::All") {
                ++out.unread;
                continue;
            }
            box.number = static_cast<int>(int_of(c, "NumberToSelect"));
            box.weights = number_list(c, "WeightsPerReward");
            const auto rewards = c.find("Rewards");
            if (rewards == c.end() || !rewards->is_array()) continue;
            for (const nlohmann::json& r : *rewards) {
                if (!r.is_object()) continue;
                std::vector<CraftRewardItem> items;
                const auto currency = r.find("Currency");
                if (currency != r.end() && currency->is_array() && !currency->empty()) ++out.unread;
                const auto item_rewards = r.find("ItemRewards");
                if (item_rewards != r.end() && item_rewards->is_array()) {
                    for (const nlohmann::json& it : *item_rewards) {
                        const auto item = it.find("Item");
                        if (item == it.end() || !item->is_object()) continue;
                        const std::string quantity = str_of(it, "Quantity");
                        if (quantity.empty()) continue;   // an empty quantity gives nothing
                        if (int_of(*item, "VariationId") != 0 || !all_digits(quantity)) {
                            ++out.unread;
                            continue;
                        }
                        CraftRewardItem x;
                        x.item = int_of(*item, "ItemId");
                        x.quantity = std::atoll(quantity.c_str());
                        if (x.item != 0 && x.quantity > 0) items.push_back(x);
                    }
                }
                const auto experience = r.find("ExperienceRewards");
                if (experience != r.end() && experience->is_array()) {
                    for (const nlohmann::json& x : *experience) {
                        const std::string type = str_of(x, "ExperienceType");
                        const std::vector<int64_t> formulas = formula_guids_of(str_of(x, "ExperienceValue"));
                        const std::string base = formulas.empty() ? std::string() : formula_name(formulas.front());
                        if (type == "EExperienceContextType::Profession") {
                            out.profession = int_of(x, "ProfessionsId");
                            out.profession_rule = profession_rule_named(base);
                            if (out.profession_rule == XpRule::Unknown && out.unknown_formula.empty()) out.unknown_formula = base.empty() ? std::string("(none)") : base;
                        } else if (type == "EExperienceContextType::Adventuring") {
                            out.adventuring_rule = adventuring_rule_named(base);
                            if (out.adventuring_rule == XpRule::Unknown && out.unknown_formula.empty()) out.unknown_formula = base.empty() ? std::string("(none)") : base;
                        } else {
                            ++out.unread;
                        }
                    }
                }
                if (!items.empty()) box.rewards.push_back(std::move(items));
            }
            if (!box.rewards.empty()) out.containers.push_back(std::move(box));
        }
    }
    for (const int64_t sub : int_list(j, "SubTablesIds")) read_craft_reward(bodies, sub, out, seen, formula_name);
}

/// The points of the curve `guid` (stat_curve), in order.
std::vector<std::pair<double, double>> stat_curve_points(sqlite3* db, int64_t guid) {
    std::vector<std::pair<double, double>> out;
    Stmt q(db, "SELECT level, value FROM stat_curve WHERE guid = ?1 ORDER BY ord");
    if (!q.ok()) return out;
    sqlite3_bind_int64(q.get(), 1, guid);
    while (sqlite3_step(q.get()) == SQLITE_ROW) out.emplace_back(sqlite3_column_double(q.get(), 0), sqlite3_column_double(q.get(), 1));
    return out;
}

}  // namespace

std::optional<CraftRecipeData> ContentDb::craft_recipe_data(std::string& error) const {
    CraftRecipeData out;
    const auto failed = [&](const char* table) {
        error = std::string("content.db ") + table + " query failed: " + db_message(db_) + " (the crafting tables are contentc version 20's: rebuild the file with this checkout's contentc)";
        return std::nullopt;
    };
    const auto unread = [&](const char* table) {
        error = std::string("content.db ") + table + " has a column of the wrong storage class";
        return std::nullopt;
    };
    {
        Stmt q(db_, "SELECT guid, name, profession_guid, tier, base_duration, std_cost, cost_guid, reward_guid, learnable, destination, fuel, blacklisted, category_tag, duration_formula, quantity_formula, quality_formula FROM craft_recipe");
        if (!q.ok()) return failed("craft_recipe");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 2) || !column_is_int(s, 3) || !column_is_int(s, 6) || !column_is_int(s, 7) || !column_is_int(s, 8) || !column_is_int(s, 10) ||
                !column_is_int(s, 11) || !(column_is_real(s, 4) || column_is_int(s, 4))) {
                return unread("craft_recipe");
            }
            CraftRecipe r;
            r.guid = sqlite3_column_int64(s, 0);
            r.name = column_text(s, 1);
            r.profession = sqlite3_column_int64(s, 2);
            r.tier = static_cast<int>(sqlite3_column_int64(s, 3));
            r.base_duration = sqlite3_column_double(s, 4);
            r.std_cost = column_text(s, 5);
            r.cost_guid = sqlite3_column_int64(s, 6);
            r.reward = sqlite3_column_int64(s, 7);
            r.learnable = sqlite3_column_int64(s, 8) != 0;
            r.inventory_destination = column_text(s, 9) == "Inventory";
            r.fuel = static_cast<int>(sqlite3_column_int64(s, 10));
            r.blacklisted = sqlite3_column_int64(s, 11) != 0;
            r.category_tag = column_text(s, 12);
            r.has_duration_formula = !column_text(s, 13).empty();
            r.has_quantity_formula = !column_text(s, 14).empty();
            r.has_quality_formula = !column_text(s, 15).empty();
            out.recipes[r.guid] = std::move(r);
        }
        if (step != SQLITE_DONE) return failed("craft_recipe");
    }
    {
        Stmt q(db_, "SELECT recipe_guid, kind, item_guid, filter_guid, tags, quantity, min_rarity, consume FROM craft_recipe_input ORDER BY recipe_guid, kind DESC, ord");
        if (!q.ok()) return failed("craft_recipe_input");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 2) || !column_is_int(s, 3) || !column_is_int(s, 5) || !column_is_int(s, 6) || !column_is_int(s, 7)) return unread("craft_recipe_input");
            const auto r = out.recipes.find(sqlite3_column_int64(s, 0));
            if (r == out.recipes.end()) continue;
            CraftInput in;
            in.primary = column_text(s, 1) == "primary";
            in.item = sqlite3_column_int64(s, 2);
            in.filter = sqlite3_column_int64(s, 3);
            in.tags = column_text(s, 4);
            in.quantity = static_cast<int>(sqlite3_column_int64(s, 5));
            in.min_rarity = static_cast<int>(sqlite3_column_int64(s, 6));
            in.consume = sqlite3_column_int64(s, 7) != 0;
            r->second.inputs.push_back(std::move(in));
        }
        if (step != SQLITE_DONE) return failed("craft_recipe_input");
    }
    std::map<int64_t, std::string> modification_names;   // the node modifications' record names, by guid: a BuildingModification predicate tells what it needs by them (a file without the table: none)
    {
        Stmt q(db_, "SELECT guid, name FROM node_modification");
        if (q.ok()) {
            int step;
            while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
                sqlite3_stmt* s = q.get();
                if (!column_is_int(s, 0)) return unread("node_modification");
                modification_names[sqlite3_column_int64(s, 0)] = column_text(s, 1);
            }
            if (step != SQLITE_DONE) return failed("node_modification");
        }
    }
    {
        Stmt q(db_, "SELECT owner_kind, owner_guid, type, node_level_n, biomes, modifications, nodes, hidden FROM craft_pred ORDER BY owner_kind, owner_guid, ord");
        if (!q.ok()) return failed("craft_pred");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 1) || !column_is_int(s, 3) || !column_is_int(s, 7)) return unread("craft_pred");
            CraftPred p;
            p.type = column_text(s, 2);
            p.node_level = static_cast<int>(sqlite3_column_int64(s, 3));
            p.biomes = column_text(s, 4);
            p.modifications = column_text(s, 5);
            p.nodes = column_text(s, 6);
            p.hidden = sqlite3_column_int64(s, 7) != 0;
            for (const int64_t mod : p.modification_ids()) {
                const auto named = modification_names.find(mod);
                p.modification_names.push_back(named == modification_names.end() ? std::string() : named->second);
            }
            const int64_t owner = sqlite3_column_int64(s, 1);
            if (column_text(s, 0) == "list") {
                out.list_preds[owner].push_back(std::move(p));
            } else if (const auto r = out.recipes.find(owner); r != out.recipes.end()) {
                r->second.preds.push_back(std::move(p));
            }
        }
        if (step != SQLITE_DONE) return failed("craft_pred");
    }
    {
        Stmt q(db_, "SELECT guid, tier_guid, value FROM craft_cost");
        if (!q.ok()) return failed("craft_cost");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) return unread("craft_cost");
            CraftCost c;
            c.tier = sqlite3_column_int64(s, 1);
            c.value = static_cast<int64_t>(std::atoll(column_text(s, 2).c_str()));
            out.costs[sqlite3_column_int64(s, 0)] = c;
        }
        if (step != SQLITE_DONE) return failed("craft_cost");
    }
    {
        Stmt q(db_, "SELECT set_guid, list_guid FROM craft_recipe_set_list ORDER BY set_guid, ord");
        if (!q.ok()) return failed("craft_recipe_set_list");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) return unread("craft_recipe_set_list");
            out.set_lists[sqlite3_column_int64(s, 0)].push_back(sqlite3_column_int64(s, 1));
        }
        if (step != SQLITE_DONE) return failed("craft_recipe_set_list");
    }
    {
        Stmt q(db_, "SELECT list_guid, recipe_guid FROM craft_recipe_list_member ORDER BY list_guid, ord");
        if (!q.ok()) return failed("craft_recipe_list_member");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) return unread("craft_recipe_list_member");
            out.list_recipes[sqlite3_column_int64(s, 0)].push_back(sqlite3_column_int64(s, 1));
        }
        if (step != SQLITE_DONE) return failed("craft_recipe_list_member");
    }
    {   // crate stations (contentc version 31): the items each tag that names a recipe input is satisfied by; a file of an older version has no such table (the tags then name no item)
        Stmt q(db_, "SELECT tag, item_guid FROM craft_tag_item ORDER BY tag, item_guid");
        if (q.ok()) {
            int step;
            while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
                sqlite3_stmt* s = q.get();
                if (!column_is_int(s, 1)) return unread("craft_tag_item");
                out.tag_items[column_text(s, 0)].push_back(sqlite3_column_int64(s, 1));
            }
            if (step != SQLITE_DONE) return failed("craft_tag_item");
            out.tags_read = true;
        }
    }
    {   // filter inputs (contentc version 47): the items each gather-item filter a recipe input names admits; a file of an older version has no such table (the filters then admit no item)
        if (!read_craft_filter_items(db_, out.filter_items, out.filters_read, error)) return std::nullopt;
    }
    {   // crafting, step 2: what each recipe yields when it is done (the reward table, its sub-tables and the names of the experience formulas)
        std::map<int64_t, std::string> bodies;
        {
            Stmt q(db_, "SELECT guid, body FROM craft_reward");
            if (!q.ok()) return failed("craft_reward");
            int step;
            while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
                sqlite3_stmt* s = q.get();
                if (!column_is_int(s, 0)) return unread("craft_reward");
                bodies[sqlite3_column_int64(s, 0)] = column_text(s, 1);
            }
            if (step != SQLITE_DONE) return failed("craft_reward");
        }
        std::map<int64_t, std::string> names;
        const auto formula_name = [&](int64_t guid) -> std::string {
            const auto known = names.find(guid);
            if (known != names.end()) return known->second;
            std::string name;
            Stmt q(db_, "SELECT name FROM record WHERE guid = ?1 AND schema = 'StatFormulaTypeRecordBase'");
            if (q.ok()) {
                sqlite3_bind_int64(q.get(), 1, guid);
                if (sqlite3_step(q.get()) == SQLITE_ROW) name = column_text(q.get(), 0);
            }
            names[guid] = name;
            return name;
        };
        for (const auto& [guid, recipe] : out.recipes) {
            if (recipe.reward == 0 || out.rewards.count(recipe.reward) != 0) continue;
            CraftReward reward;
            std::vector<int64_t> seen;
            read_craft_reward(bodies, recipe.reward, reward, seen, formula_name);
            out.rewards.emplace(recipe.reward, std::move(reward));
        }
        out.xp_curves.kill = stat_curve_points(db_, kCurveBaseKillXp);
        out.xp_curves.tier[0] = stat_curve_points(db_, kCurveTierModNovice);
        out.xp_curves.tier[1] = stat_curve_points(db_, kCurveTierModApprentice);
        out.xp_curves.tier[2] = stat_curve_points(db_, kCurveTierModJourneyman);
    }
    {   // crafting quality: the curves of the artisan equations and the rating stats of the crafting and processing professions (the names are matched without case: LumberMilling / Lumbermilling)
        ArtisanData& a = out.artisan;
        const auto curve_named = [&](const std::string& name) {
            ArtisanData::Curve points;
            Stmt q(db_, "SELECT level, value FROM stat_curve WHERE name = ?1 ORDER BY ord");
            if (!q.ok()) return points;
            sqlite3_bind_text(q.get(), 1, name.c_str(), static_cast<int>(name.size()), SQLITE_TRANSIENT);
            while (sqlite3_step(q.get()) == SQLITE_ROW) points.emplace_back(sqlite3_column_double(q.get(), 0), sqlite3_column_double(q.get(), 1));
            return points;
        };
        a.crafting_quality = curve_named("CraftingQuality");
        a.crafting_xp = curve_named("CraftingXP");
        a.processing_time = curve_named("ProcessingTime");
        a.processing_xp = curve_named("ProcessingXP");
        static const char* const kRarities[] = {"Common", "Uncommon", "Rare", "Heroic", "Epic", "Legendary"};
        for (int i = 0; i < 5; ++i) a.rarity_step[i] = curve_named(std::string("ProcessingRarityIncrease_") + kRarities[i]);
        for (int i = 0; i < 6; ++i) a.quantity_chance[i] = curve_named(std::string("ProcessingQuantityChance_") + kRarities[i]);
        const auto lower_of = [](std::string s) {
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        };
        std::map<std::string, int64_t> rating;   // the lower case name of a rating stat -> its guid
        {
            Stmt q(db_, "SELECT guid, name FROM stat_def WHERE name LIKE 'Artisan%Rating'");
            if (q.ok()) {
                while (sqlite3_step(q.get()) == SQLITE_ROW) {
                    if (column_is_int(q.get(), 0)) rating[lower_of(column_text(q.get(), 1))] = sqlite3_column_int64(q.get(), 0);
                }
            }
        }
        const auto stat_of = [&](const std::string& name) -> int64_t {
            const auto it = rating.find(lower_of(name));
            return it == rating.end() ? 0 : it->second;
        };
        a.general_crafting.quality = stat_of("Artisan_Crafting_Quality_Rating");
        a.general_crafting.xp = stat_of("Artisan_Crafting_XP_Rating");
        a.general_processing.processing = true;
        a.general_processing.time = stat_of("Artisan_Processing_Time_Rating");
        a.general_processing.quantity = stat_of("Artisan_Processing_Quantity_Rating");
        a.general_processing.rarity = stat_of("Artisan_Processing_Rarity_Rating");
        a.general_processing.xp = stat_of("Artisan_Processing_XP_Rating");
        Stmt q(db_, "SELECT guid, name, category FROM profession");
        if (q.ok()) {
            while (sqlite3_step(q.get()) == SQLITE_ROW) {
                if (!column_is_int(q.get(), 0)) continue;
                const int64_t guid = sqlite3_column_int64(q.get(), 0);
                const std::string name = column_text(q.get(), 1), category = column_text(q.get(), 2);
                ArtisanProfession p;
                if (category == "Crafting") {
                    p.quality = stat_of("Artisan_Crafting_" + name + "_Quality_Rating");
                    p.xp = stat_of("Artisan_Crafting_" + name + "_XP_Rating");
                    if (p.quality != 0 || p.xp != 0) {
                        a.by_profession[guid] = p;
                        ++a.crafting_professions;
                    }
                } else if (category == "Processing") {
                    p.processing = true;
                    p.time = stat_of("Artisan_Processing_" + name + "_Time_Rating");
                    p.quantity = stat_of("Artisan_Processing_" + name + "_Quantity_Rating");
                    p.rarity = stat_of("Artisan_Processing_" + name + "_Rarity_Rating");
                    p.xp = stat_of("Artisan_Processing_" + name + "_XP_Rating");
                    if (p.time != 0 || p.quantity != 0 || p.rarity != 0 || p.xp != 0) {
                        a.by_profession[guid] = p;
                        ++a.processing_professions;
                    }
                }
            }
        }
    }
    return out;
}

namespace {

/// The costs of warehouse_tab.costs / warehouse_chunk.costs ([{"c": guid, "ty": type id, "v": "5", "m": "1"}]); false when the text does not read.
bool parse_warehouse_costs(const std::string& text, std::vector<WarehouseCostRow>& out) {
    out.clear();
    if (text.empty()) return true;
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_array()) return false;
    for (const auto& c : j) {
        if (!c.is_object()) return false;
        WarehouseCostRow r;
        if (const auto it = c.find("c"); it != c.end() && it->is_number_integer()) r.currency = it->get<int64_t>();
        if (const auto it = c.find("ty"); it != c.end() && it->is_number_integer()) r.type_id = it->get<int64_t>();
        if (const auto it = c.find("v"); it != c.end() && it->is_string()) r.value = it->get<std::string>();
        if (const auto it = c.find("m"); it != c.end() && it->is_string()) r.multiplier = it->get<std::string>();
        out.push_back(std::move(r));
    }
    return true;
}

}  // namespace

std::optional<WarehouseData> ContentDb::warehouse_data(std::string& error) const {
    WarehouseData out;
    const auto failed = [&](const char* table) {
        error = std::string("content.db ") + table + " query failed: " + db_message(db_) + " (the warehouse tables are contentc version 25's, the jobs' version 58's: rebuild the file with this checkout's contentc)";
        return std::nullopt;
    };
    const auto unread = [&](const char* table, int64_t guid) {
        error = std::string("content.db ") + table + " row " + std::to_string(guid) + " does not read";
        return std::nullopt;
    };
    {
        Stmt q(db_, "SELECT node_guid, resource_def, crate_def, chunks_def FROM warehouse_node");
        if (!q.ok()) return failed("warehouse_node");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (int c = 0; c < 4; ++c) {
                if (!column_is_int(s, c)) return unread("warehouse_node", 0);
            }
            out.nodes[sqlite3_column_int64(s, 0)] = {sqlite3_column_int64(s, 1), sqlite3_column_int64(s, 2), sqlite3_column_int64(s, 3)};
        }
        if (step != SQLITE_DONE) return failed("warehouse_node");
    }
    {
        Stmt q(db_, "SELECT guid, name, columns, rows FROM warehouse_def");
        if (!q.ok()) return failed("warehouse_def");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 2) || !column_is_int(s, 3)) return unread("warehouse_def", 0);
            WarehouseDefRow d;
            d.guid = sqlite3_column_int64(s, 0);
            d.name = column_text(s, 1);
            d.columns = static_cast<int>(sqlite3_column_int64(s, 2));
            d.rows = static_cast<int>(sqlite3_column_int64(s, 3));
            out.defs[d.guid] = std::move(d);
        }
        if (step != SQLITE_DONE) return failed("warehouse_def");
    }
    {
        Stmt q(db_, "SELECT def_guid, tab_guid FROM warehouse_def_tab ORDER BY def_guid, ord");
        if (!q.ok()) return failed("warehouse_def_tab");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) return unread("warehouse_def_tab", 0);
            const auto it = out.defs.find(sqlite3_column_int64(s, 0));
            if (it != out.defs.end()) it->second.tabs.push_back(sqlite3_column_int64(s, 1));
        }
        if (step != SQLITE_DONE) return failed("warehouse_def_tab");
    }
    {
        Stmt q(db_, "SELECT guid, name, storage_type, member, specializable, requirement, costs FROM warehouse_tab");
        if (!q.ok()) return failed("warehouse_tab");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 2) || !column_is_int(s, 3) || !column_is_int(s, 4)) return unread("warehouse_tab", 0);
            WarehouseTabRow t;
            t.guid = sqlite3_column_int64(s, 0);
            t.name = column_text(s, 1);
            t.storage_type = static_cast<int>(sqlite3_column_int64(s, 2));
            t.member = sqlite3_column_int64(s, 3) != 0;
            t.specializable = sqlite3_column_int64(s, 4) != 0;
            t.requirement = column_text(s, 5);
            if (!parse_warehouse_costs(column_text(s, 6), t.costs)) return unread("warehouse_tab", t.guid);
            out.tabs[t.guid] = std::move(t);
        }
        if (step != SQLITE_DONE) return failed("warehouse_tab");
    }
    {
        Stmt q(db_, "SELECT def_guid, chunk_guid FROM warehouse_chunks_def_chunk ORDER BY def_guid, ord");
        if (!q.ok()) return failed("warehouse_chunks_def_chunk");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) return unread("warehouse_chunks_def_chunk", 0);
            out.chunk_defs[sqlite3_column_int64(s, 0)].push_back(sqlite3_column_int64(s, 1));
        }
        if (step != SQLITE_DONE) return failed("warehouse_chunks_def_chunk");
    }
    {
        Stmt q(db_, "SELECT guid, name, size, level, requirement, costs FROM warehouse_chunk");
        if (!q.ok()) return failed("warehouse_chunk");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 2) || !column_is_int(s, 3)) return unread("warehouse_chunk", 0);
            WarehouseChunkRow c;
            c.guid = sqlite3_column_int64(s, 0);
            c.name = column_text(s, 1);
            c.size = static_cast<int>(sqlite3_column_int64(s, 2));
            c.level = static_cast<int>(sqlite3_column_int64(s, 3));
            c.requirement = column_text(s, 4);
            if (!parse_warehouse_costs(column_text(s, 5), c.costs)) return unread("warehouse_chunk", c.guid);
            out.chunks[c.guid] = std::move(c);
        }
        if (step != SQLITE_DONE) return failed("warehouse_chunk");
    }
    {
        Stmt q(db_, "SELECT guid, name, display_name, override_guid, columns, rows, storage_type FROM warehouse_specialization");
        if (!q.ok()) return failed("warehouse_specialization");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 3) || !column_is_int(s, 4) || !column_is_int(s, 5) || !column_is_int(s, 6)) return unread("warehouse_specialization", 0);
            WarehouseSpecializationRow j;
            j.guid = sqlite3_column_int64(s, 0);
            j.name = column_text(s, 1);
            j.display_name = column_text(s, 2);
            j.override_guid = sqlite3_column_int64(s, 3);
            j.columns = static_cast<int>(sqlite3_column_int64(s, 4));
            j.rows = static_cast<int>(sqlite3_column_int64(s, 5));
            j.storage_type = static_cast<int>(sqlite3_column_int64(s, 6));
            out.specializations[j.guid] = std::move(j);
        }
        if (step != SQLITE_DONE) return failed("warehouse_specialization");
    }
    // bigger stacks: each definition's stack-size stats at the quality the definition itself has (a bag worn at a quality takes the value of that quality's rarity; a definition is made at its
    // default quality).  A file older than contentc version 24 has none, and a definition with no such stat gives the tab none.
    for (auto& [guid, j] : out.specializations) {
        std::string why;
        const std::vector<BagStackMod> rows = bag_stack_mods(j.override_guid, why);
        if (!why.empty()) {
            error = why;
            return std::nullopt;
        }
        if (rows.empty()) continue;
        const std::optional<ItemRecord> definition = item(j.override_guid, why);
        if (!definition) {
            error = why.empty() ? "content.db warehouse_specialization row " + std::to_string(guid) + " names an item the file does not hold" : why;
            return std::nullopt;
        }
        const double quality = static_cast<double>(std::max(1, definition->default_quality));
        for (const BagStackMod& m : rows) j.stack_mods.push_back(items::StackMod{m.tag, m.action, static_cast<float>(definition->stat_at(m.values, quality, /*round_half_up=*/false))});
    }
    return out;
}

std::optional<CommissionData> ContentDb::commission_data(std::string& error) const {
    CommissionData out;
    const auto failed = [&](const char* table) {
        error = std::string("content.db ") + table + " query failed: " + db_message(db_) + " (the commission tables are the commission boards': rebuild the file with this checkout's contentc)";
        return std::nullopt;
    };
    const auto unread = [&](const char* table, int64_t guid) {
        error = std::string("content.db ") + table + " row " + std::to_string(guid) + " does not read";
        return std::nullopt;
    };
    {
        Stmt q(db_, "SELECT guid, name, per_board, refresh_minutes, filter FROM commission_board");
        if (!q.ok()) return failed("commission_board");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 2) || !column_is_int(s, 3)) return unread("commission_board", 0);
            CommissionBoardRow b;
            b.guid = sqlite3_column_int64(s, 0);
            b.name = column_text(s, 1);
            b.per_board = static_cast<int>(sqlite3_column_int64(s, 2));
            b.refresh_minutes = static_cast<int>(sqlite3_column_int64(s, 3));
            b.filter = parse_tag_query(column_text(s, 4));
            out.boards[b.guid] = std::move(b);
        }
        if (step != SQLITE_DONE) return failed("commission_board");
    }
    {
        Stmt q(db_, "SELECT guid, name, tags, disabled, quest_guid FROM commission ORDER BY guid");
        if (!q.ok()) return failed("commission");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 3) || !column_is_int(s, 4)) return unread("commission", 0);
            CommissionRow c;
            c.guid = sqlite3_column_int64(s, 0);
            c.name = column_text(s, 1);
            const nlohmann::json tags = nlohmann::json::parse(column_text(s, 2), nullptr, false);
            if (tags.is_discarded() || !tags.is_array()) return unread("commission", c.guid);
            for (const auto& t : tags) {
                if (!t.is_string()) return unread("commission", c.guid);
                c.tags.push_back(lower_case(t.get<std::string>()));
            }
            c.disabled = sqlite3_column_int64(s, 3) != 0;
            c.quest = sqlite3_column_int64(s, 4);
            out.commissions.push_back(std::move(c));
        }
        if (step != SQLITE_DONE) return failed("commission");
    }
    {
        Stmt q(db_, "SELECT instance_guid, board_guid FROM commission_board_instance");
        if (!q.ok()) return failed("commission_board_instance");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) return unread("commission_board_instance", 0);
            out.board_of_instance[sqlite3_column_int64(s, 0)] = sqlite3_column_int64(s, 1);
        }
        if (step != SQLITE_DONE) return failed("commission_board_instance");
    }
    return out;
}

std::optional<VendorData> ContentDb::vendor_data(std::string& error) const {
    VendorData out;
    const auto failed = [&](const char* table) {
        error = std::string("content.db ") + table + " query failed: " + db_message(db_) + " (the vendor tables are contentc version 18's: rebuild the file with this checkout's contentc)";
        return std::nullopt;
    };
    const auto unread = [&](const char* table) {
        error = std::string("content.db ") + table + " has a column of the wrong storage class";
        return std::nullopt;
    };
    {
        Stmt q(db_, "SELECT d.guid, d.name, d.operations, COALESCE(x.tax_tag, ''), COALESCE(x.blacklisted, 0) FROM vendor_def d LEFT JOIN vendor_def_data x ON x.vendor_guid = d.guid");
        if (!q.ok()) return failed("vendor_def");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 2)) return unread("vendor_def");
            VendorData::Def d;
            d.name = column_text(s, 1);
            d.operations = sqlite3_column_int64(s, 2);
            d.tax_tag = column_text(s, 3);
            d.blacklisted = sqlite3_column_int64(s, 4) != 0;
            out.defs[sqlite3_column_int64(s, 0)] = std::move(d);
        }
        if (step != SQLITE_DONE) return failed("vendor_def");
    }
    {
        Stmt q(db_, "SELECT source_kind, source_guid, vendor_guid FROM npc_vendor_link");
        if (!q.ok()) return failed("npc_vendor_link");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 1) || !column_is_int(s, 2)) return unread("npc_vendor_link");
            (column_text(s, 0) == "instance" ? out.instance_links : out.asset_links)[sqlite3_column_int64(s, 1)] = sqlite3_column_int64(s, 2);
        }
        if (step != SQLITE_DONE) return failed("npc_vendor_link");
    }
    {
        Stmt q(db_, "SELECT vendor_guid, inventory_guid, ord, item_guid, variation_guid, offer_guid, currency_guid, price FROM vendor_price ORDER BY vendor_guid, inventory_guid, ord, offer_guid, currency_guid");
        if (!q.ok()) return failed("vendor_price");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            for (int c = 0; c < 8; ++c) {
                if (!column_is_int(s, c)) return unread("vendor_price");
            }
            VendorPriceRow r;
            r.inventory = sqlite3_column_int64(s, 1);
            r.ord = static_cast<int>(sqlite3_column_int64(s, 2));
            r.item = sqlite3_column_int64(s, 3);
            r.variation = sqlite3_column_int64(s, 4);
            r.offer = sqlite3_column_int64(s, 5);
            r.currency = sqlite3_column_int64(s, 6);
            r.price = sqlite3_column_int64(s, 7);
            out.prices[sqlite3_column_int64(s, 0)][r.item].push_back(r);
        }
        if (step != SQLITE_DONE) return failed("vendor_price");
    }
    {   // the tabs of each def, in order (the window's list of what is unavailable counts them)
        Stmt q(db_, "SELECT vendor_guid, inventory_guid FROM vendor_def_inventory ORDER BY vendor_guid, ord");
        if (!q.ok()) return failed("vendor_def_inventory");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) return unread("vendor_def_inventory");
            const auto def = out.defs.find(sqlite3_column_int64(s, 0));
            if (def != out.defs.end()) def->second.inventories.push_back(sqlite3_column_int64(s, 1));
        }
        if (step != SQLITE_DONE) return failed("vendor_def_inventory");
    }
    {
        Stmt q(db_, "SELECT inventory_guid, listing_ord, expression, failure, hidden FROM vendor_availability ORDER BY inventory_guid, listing_ord, ord");
        if (!q.ok()) return failed("vendor_availability");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) return unread("vendor_availability");
            VendorPredicateRow p;
            p.expression = column_text(s, 2);
            p.failure = column_text(s, 3);
            p.hidden = sqlite3_column_int64(s, 4) != 0;
            out.predicates[{sqlite3_column_int64(s, 0), static_cast<int>(sqlite3_column_int64(s, 1))}].push_back(std::move(p));
        }
        if (step != SQLITE_DONE) return failed("vendor_availability");
    }
    {   // the selling step: the price modifiers and the sell filters, and the chain each def holds
        Stmt q(db_, "SELECT guid, name, contexts, operation, source, factor, expression, curve, filter, currencies, children FROM vendor_modifier");
        if (!q.ok()) return failed("vendor_modifier");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 2)) return unread("vendor_modifier");
            VendorModifier m;
            m.guid = sqlite3_column_int64(s, 0);
            m.name = column_text(s, 1);
            m.contexts = sqlite3_column_int64(s, 2);
            m.operation = column_text(s, 3);
            m.source = column_text(s, 4);
            m.factor = column_text(s, 5);
            m.expression = column_text(s, 6);
            const nlohmann::json curve = nlohmann::json::parse(column_text(s, 7), nullptr, false);
            if (curve.is_array()) {
                for (const auto& k : curve) {
                    if (!k.is_array() || k.size() < 3 || !k[0].is_number() || !k[1].is_number() || !k[2].is_string()) continue;
                    m.curve.push_back({k[0].get<double>(), k[1].get<double>(), k[2].get<std::string>()});
                }
            }
            m.filter = parse_tag_query(column_text(s, 8));
            m.currencies = int_array(column_text(s, 9));
            m.children = int_array(column_text(s, 10));
            const int64_t guid = m.guid;
            out.modifiers[guid] = std::move(m);
        }
        if (step != SQLITE_DONE) return failed("vendor_modifier");
    }
    {
        Stmt q(db_, "SELECT guid, filter, whitelist FROM vendor_sell_filter");
        if (!q.ok()) return failed("vendor_sell_filter");
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0)) return unread("vendor_sell_filter");
            VendorSellFilter f;
            f.filter = parse_tag_query(column_text(s, 1));
            for (const int64_t item : int_array(column_text(s, 2))) f.whitelist.insert(item);
            out.sell_filters[sqlite3_column_int64(s, 0)] = std::move(f);
        }
        if (step != SQLITE_DONE) return failed("vendor_sell_filter");
    }
    struct Chain {
        const char* table;
        const char* sql;
        bool        modifiers;
    };
    for (const Chain& chain : {Chain{"vendor_def_modifier", "SELECT vendor_guid, modifier_guid FROM vendor_def_modifier ORDER BY vendor_guid, ord", true},
                               Chain{"vendor_def_sell_filter", "SELECT vendor_guid, filter_guid FROM vendor_def_sell_filter ORDER BY vendor_guid, ord", false}}) {
        Stmt q(db_, chain.sql);
        if (!q.ok()) return failed(chain.table);
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            sqlite3_stmt* s = q.get();
            if (!column_is_int(s, 0) || !column_is_int(s, 1)) return unread(chain.table);
            const auto def = out.defs.find(sqlite3_column_int64(s, 0));
            if (def == out.defs.end()) continue;
            (chain.modifiers ? def->second.modifiers : def->second.sell_filters).push_back(sqlite3_column_int64(s, 1));
        }
        if (step != SQLITE_DONE) return failed(chain.table);
    }
    return out;
}

void ContentDb::load_percent_stats() {
    percent_stats_.clear();
    Stmt q(db_, kPercentStatsSql);
    if (!q.ok()) return;   // a file of an older version has no such column: no stat is a percentage
    while (sqlite3_step(q.get()) == SQLITE_ROW) {
        if (column_is_int(q.get(), 0)) percent_stats_.insert(sqlite3_column_int64(q.get(), 0));
    }
}

std::optional<std::vector<EquippedEffect>> ContentDb::item_equipped_effects(int64_t item, std::string& error) const {
    error.clear();
    std::vector<EquippedEffect> out;
    Stmt q(db_, kEquippedEffectSql);
    if (!q.ok()) return out;   // a file of an older version has no such table: no item has an equipped effect
    sqlite3_bind_int64(q.get(), 1, item);
    int step;
    while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
        for (int c = 0; c < 4; ++c) {
            if (!column_is_int(q.get(), c)) {
                error = "content.db item_equipped_effect of item " + std::to_string(item) + " has a column of the wrong storage class";
                return std::nullopt;
            }
        }
        EquippedEffect e;
        e.effect = sqlite3_column_int64(q.get(), 0);
        e.min_rarity = static_cast<int>(std::clamp<int64_t>(sqlite3_column_int64(q.get(), 1), 0, 6));
        e.max_rarity = static_cast<int>(std::clamp<int64_t>(sqlite3_column_int64(q.get(), 2), 0, 6));
        e.stacks = static_cast<int>(std::max<int64_t>(1, sqlite3_column_int64(q.get(), 3)));
        out.push_back(e);
    }
    if (step != SQLITE_DONE) {
        error = "content.db item_equipped_effect query failed: " + db_message(db_);
        return std::nullopt;
    }
    return out;
}

std::optional<ItemSaleFacts> ContentDb::item_sale(int64_t item, std::string& error) const {
    error.clear();
    ItemSaleFacts out;
    const std::string rebuild = " (the sale tables are contentc version 19's: rebuild the file with this checkout's contentc)";
    int64_t curve = 0;
    {
        Stmt q(db_, "SELECT v.vendorable, v.blacklisted, v.rarity_min, v.rarity_max, i.level, i.quality_curve_guid FROM item_vendor v JOIN item i ON i.guid = v.item_guid WHERE v.item_guid = ?1");
        if (!q.ok()) {
            error = "content.db item_vendor query failed: " + db_message(db_) + rebuild;
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, item);
        const int step = sqlite3_step(q.get());
        if (step == SQLITE_DONE) return out;   // no such item: known stays false
        if (step != SQLITE_ROW) {
            error = "content.db item_vendor query failed: " + db_message(db_);
            return std::nullopt;
        }
        for (int c = 0; c < 6; ++c) {
            if (!column_is_int(q.get(), c)) {
                error = "content.db item_vendor of item " + std::to_string(item) + " has a column of the wrong storage class";
                return std::nullopt;
            }
        }
        out.known = true;
        out.vendorable = sqlite3_column_int64(q.get(), 0) != 0;
        out.blacklisted = sqlite3_column_int64(q.get(), 1) != 0;
        out.rarity_min = static_cast<int>(std::clamp<int64_t>(sqlite3_column_int64(q.get(), 2), 0, 6));
        out.rarity_max = static_cast<int>(std::clamp<int64_t>(sqlite3_column_int64(q.get(), 3), 0, 6));
        out.level = static_cast<int>(sqlite3_column_int64(q.get(), 4));
        curve = sqlite3_column_int64(q.get(), 5);
    }
    {   // the tags, each with its parents ("item.consumable.food" holds "item.consumable" and "item")
        Stmt q(db_, "SELECT tag FROM item_tag WHERE item_guid = ?1");
        if (!q.ok()) {
            error = "content.db item_tag query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, item);
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            std::string tag = lower_case(column_text(q.get(), 0));
            while (!tag.empty()) {
                out.tags.insert(tag);
                const size_t dot = tag.rfind('.');
                if (dot == std::string::npos) break;
                tag.resize(dot);
            }
        }
        if (step != SQLITE_DONE) {
            error = "content.db item_tag query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    if (curve != 0) {
        Stmt q(db_, "SELECT x, y FROM quality_curve WHERE guid = ?1 ORDER BY ord");
        if (!q.ok()) {
            error = "content.db quality_curve query failed: " + db_message(db_);
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, curve);
        int step;
        int rows = 0;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            if (rows < items::kRarityCount) out.bands[static_cast<size_t>(rows)] = {sqlite3_column_double(q.get(), 0), sqlite3_column_double(q.get(), 1)};
            ++rows;
        }
        if (step != SQLITE_DONE) {
            error = "content.db quality_curve query failed: " + db_message(db_);
            return std::nullopt;
        }
        out.has_curve = rows == items::kRarityCount;   // a curve of any other length is none: the item reads its RarityMin
    }
    {
        Stmt q(db_, "SELECT rarity, currency_guid, price FROM item_sell_value WHERE item_guid = ?1");
        if (!q.ok()) {
            error = "content.db item_sell_value query failed: " + db_message(db_) + rebuild;
            return std::nullopt;
        }
        sqlite3_bind_int64(q.get(), 1, item);
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            if (!column_is_int(q.get(), 0) || !column_is_int(q.get(), 1) || !column_is_int(q.get(), 2)) {
                error = "content.db item_sell_value of item " + std::to_string(item) + " has a column of the wrong storage class";
                return std::nullopt;
            }
            out.values[{static_cast<int>(sqlite3_column_int64(q.get(), 0)), sqlite3_column_int64(q.get(), 1)}] = sqlite3_column_int64(q.get(), 2);
        }
        if (step != SQLITE_DONE) {
            error = "content.db item_sell_value query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    {
        Stmt probe(db_, "SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'item_sell_value_expr'");
        if (!probe.ok()) {
            error = "content.db item_sell_value_expr probe failed: " + db_message(db_);
            return std::nullopt;
        }
        if (sqlite3_step(probe.get()) == SQLITE_ROW) {
            Stmt q(db_, "SELECT x.rarity, x.currency_guid, e.program FROM item_sell_value_expr x JOIN ab_expr e ON e.id = x.expr_id WHERE x.item_guid = ?1 AND e.program >= 0");
            if (!q.ok()) {
                error = "content.db item_sell_value_expr query failed: " + db_message(db_);
                return std::nullopt;
            }
            sqlite3_bind_int64(q.get(), 1, item);
            int step;
            while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
                if (!column_is_int(q.get(), 0) || !column_is_int(q.get(), 1) || !column_is_int(q.get(), 2)) {
                    error = "content.db item_sell_value_expr of item " + std::to_string(item) + " has a column of the wrong storage class";
                    return std::nullopt;
                }
                out.value_expr_programs[{static_cast<int>(sqlite3_column_int64(q.get(), 0)), sqlite3_column_int64(q.get(), 1)}] = sqlite3_column_int64(q.get(), 2);
            }
            if (step != SQLITE_DONE) {
                error = "content.db item_sell_value_expr query failed: " + db_message(db_);
                return std::nullopt;
            }
        }
    }
    return out;
}

std::optional<MountData> ContentDb::mount_data(std::string& error) const {
    MountData out;
    const std::string rebuild = " (the mount tables are contentc version 11's: rebuild the file with this checkout's contentc)";
    const auto wrong = [&](const char* table) {
        error = std::string("content.db ") + table + " has a column of the wrong storage class";
        return std::optional<MountData>{};
    };
    {
        Stmt q(db_, kMountSql);
        if (!q.ok()) {
            error = "content.db mount query failed: " + db_message(db_) + rebuild;
            return std::nullopt;
        }
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            for (const int c : {0, 6, 7, 8, 9, 10, 11, 12, 13, 14})
                if (!column_is_int(q.get(), c)) return wrong("mount");
            MountRow r;
            r.item = sqlite3_column_int64(q.get(), 0);
            r.item_name = column_text(q.get(), 1);
            r.kind = column_text(q.get(), 2);
            r.blueprint_path = column_text(q.get(), 3);
            r.blueprint = column_text(q.get(), 4);
            r.activation = column_text(q.get(), 5);
            r.cast_ability = sqlite3_column_int64(q.get(), 6);
            r.level = static_cast<int>(sqlite3_column_int64(q.get(), 7));
            r.ground_pct = static_cast<int>(sqlite3_column_int64(q.get(), 8));
            r.flying_pct = static_cast<int>(sqlite3_column_int64(q.get(), 9));
            r.water_pct = static_cast<int>(sqlite3_column_int64(q.get(), 10));
            r.health_pct = static_cast<int>(sqlite3_column_int64(q.get(), 11));
            r.mule = sqlite3_column_int64(q.get(), 12) != 0;
            r.crate_capacity = static_cast<int>(sqlite3_column_int64(q.get(), 13));
            r.tradeable = sqlite3_column_int64(q.get(), 14) != 0;
            r.description = column_text(q.get(), 15);
            out.mounts.push_back(std::move(r));
        }
        if (step != SQLITE_DONE) {
            error = "content.db mount query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    {   // each mount's name for its nameplate: its item's display name (contentc version 16); a file without the column leaves it empty
        Stmt q(db_, kItemNameSql);
        if (q.ok()) {
            for (MountRow& r : out.mounts) {
                sqlite3_reset(q.get());
                sqlite3_bind_int64(q.get(), 1, r.item);
                if (sqlite3_step(q.get()) == SQLITE_ROW) r.display_name = shown_mount_name(column_text(q.get(), 0));
            }
        }
    }
    {
        Stmt q(db_, kMountStatSql);
        if (!q.ok()) {
            error = "content.db mount_stat query failed: " + db_message(db_) + rebuild;
            return std::nullopt;
        }
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            if (!column_is_int(q.get(), 0) || !column_is_int(q.get(), 1)) return wrong("mount_stat");
            MountStatRow r;
            r.level = static_cast<int>(sqlite3_column_int64(q.get(), 0));
            r.stat = sqlite3_column_int64(q.get(), 1);
            r.stat_name = column_text(q.get(), 2);
            r.value = sqlite3_column_double(q.get(), 3);
            out.stats.push_back(std::move(r));
        }
        if (step != SQLITE_DONE) {
            error = "content.db mount_stat query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    {
        Stmt q(db_, kMountAbilitySql);
        if (!q.ok()) {
            error = "content.db mount_ability query failed: " + db_message(db_) + rebuild;
            return std::nullopt;
        }
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            if (!column_is_int(q.get(), 0) || !column_is_int(q.get(), 3) || !column_is_int(q.get(), 4)) return wrong("mount_ability");
            MountAbilityRow r;
            r.ability = sqlite3_column_int64(q.get(), 0);
            r.name = column_text(q.get(), 1);
            r.role = column_text(q.get(), 2);
            r.usable_while_mounted = sqlite3_column_int64(q.get(), 3) != 0;
            r.auto_dismount = sqlite3_column_int64(q.get(), 4) != 0;
            out.abilities.push_back(std::move(r));
        }
        if (step != SQLITE_DONE) {
            error = "content.db mount_ability query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    {
        Stmt q(db_, kMountEffectSql);
        if (!q.ok()) {
            error = "content.db mount_effect query failed: " + db_message(db_) + rebuild;
            return std::nullopt;
        }
        int step;
        while ((step = sqlite3_step(q.get())) == SQLITE_ROW) {
            for (const int c : {0, 3, 4, 6, 7, 9})
                if (!column_is_int(q.get(), c)) return wrong("mount_effect");
            MountEffectRow r;
            r.effect = sqlite3_column_int64(q.get(), 0);
            r.name = column_text(q.get(), 1);
            r.kind = column_text(q.get(), 2);
            r.tier = static_cast<int>(sqlite3_column_int64(q.get(), 3));
            r.stat = sqlite3_column_int64(q.get(), 4);
            r.value = sqlite3_column_double(q.get(), 5);
            r.relative = sqlite3_column_int64(q.get(), 6) != 0;
            r.infinite = sqlite3_column_int64(q.get(), 7) != 0;
            r.duration = sqlite3_column_double(q.get(), 8);
            r.force_dismount = sqlite3_column_int64(q.get(), 9) != 0;
            out.effects.push_back(std::move(r));
        }
        if (step != SQLITE_DONE) {
            error = "content.db mount_effect query failed: " + db_message(db_);
            return std::nullopt;
        }
    }
    return out;
}


ContentGearCatalog::ContentGearCatalog(const ContentDb& db) : db_(db) {
    if (auto names = db.equip_slot_names(error_)) slots_ = std::move(*names);
}

const stats::ItemGear* ContentGearCatalog::item(int64_t record) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (const auto it = items_.find(record); it != items_.end()) return it->second.get();
    std::string error;
    auto g = db_.item_gear(record, error);
    if (!g) {
        if (!error.empty()) spdlog::error("[content] {}", error);
        return nullptr;   // not kept: a record that is none is asked about rarely, and a query that failed may work next time
    }
    auto& slot = items_[record];
    slot = std::make_unique<stats::ItemGear>(std::move(*g));
    return slot.get();
}

const stats::SetBonus* ContentGearCatalog::set(int64_t guid) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (const auto it = sets_.find(guid); it != sets_.end()) return it->second.get();
    std::string error;
    auto s = db_.set_bonus(guid, error);
    if (!s) {
        if (!error.empty()) spdlog::error("[content] {}", error);
        return nullptr;
    }
    auto& slot = sets_[guid];
    slot = std::make_unique<stats::SetBonus>(std::move(*s));
    return slot.get();
}

std::string ContentGearCatalog::slot_name(int slot) const {
    const auto it = slots_.find(slot);
    return it != slots_.end() ? it->second : "Slot" + std::to_string(slot);
}

namespace {

bool has_war_table(sqlite3* db, const char* name, std::string& error) {
    Stmt probe(db, "SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = ?1");
    if (!probe.ok()) {
        error = std::string("content.db war table check failed: ") + sqlite3_errmsg(db);
        return false;
    }
    sqlite3_bind_text(probe.get(), 1, name, -1, SQLITE_STATIC);
    const int step = sqlite3_step(probe.get());
    if (step == SQLITE_ROW) return true;
    if (step != SQLITE_DONE) error = std::string("content.db war table check failed: ") + sqlite3_errmsg(db);
    return false;
}

bool parse_phase_guid_list(const std::string& text, std::vector<int64_t>& out) {
    out.clear();
    if (text.empty()) return true;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t comma = text.find(',', start);
        const size_t end = comma == std::string::npos ? text.size() : comma;
        if (end == start) return false;
        const std::string token = text.substr(start, end - start);
        char* parsed_end = nullptr;
        const long long v = std::strtoll(token.c_str(), &parsed_end, 10);
        if (!parsed_end || *parsed_end != '\0') return false;
        out.push_back(static_cast<int64_t>(v));
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return true;
}

}  // namespace

std::optional<WarConstants> ContentDb::war_constants(std::string& error) const {
    error.clear();
    if (!has_war_table(db_, "war_constants", error)) return std::nullopt;
    Stmt q(db_, "SELECT guid, name, max_war_declaration_charges, charge_recovery_seconds FROM war_constants ORDER BY guid LIMIT 1");
    if (!q.ok()) {
        error = "content.db war_constants query failed: " + db_message(db_);
        return std::nullopt;
    }
    const int step = sqlite3_step(q.get());
    if (step == SQLITE_DONE) return std::nullopt;
    if (step != SQLITE_ROW) {
        error = "content.db war_constants query failed: " + db_message(db_);
        return std::nullopt;
    }
    if (!column_is_int(q.get(), 0) || !column_is_text(q.get(), 1) || !column_is_int(q.get(), 2) || !column_is_int(q.get(), 3)) {
        error = "content.db war_constants has a column of the wrong storage class";
        return std::nullopt;
    }
    const int64_t max_charges = sqlite3_column_int64(q.get(), 2);
    const int64_t recovery = sqlite3_column_int64(q.get(), 3);
    if (max_charges < 0 || max_charges > 64 || recovery < 0) {
        error = "content.db war_constants has out-of-range values";
        return std::nullopt;
    }
    WarConstants out;
    out.guid = sqlite3_column_int64(q.get(), 0);
    out.name = column_text(q.get(), 1);
    out.max_war_declaration_charges = static_cast<int32_t>(max_charges);
    out.charge_recovery_seconds = recovery;
    return out;
}

std::optional<WarDef> ContentDb::war_def(int64_t guid, std::string& error) const {
    error.clear();
    if (!has_war_table(db_, "war_def", error)) return std::nullopt;
    Stmt q(db_, "SELECT guid, name, display_name, war_type, cooldown_duration_seconds, apply_cooldown_to, victory_point_table_guid, phase_guids "
                "FROM war_def WHERE guid = ?1");
    if (!q.ok()) {
        error = "content.db war_def query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_bind_int64(q.get(), 1, guid);
    const int step = sqlite3_step(q.get());
    if (step == SQLITE_DONE) return std::nullopt;
    if (step != SQLITE_ROW) {
        error = "content.db war_def query failed: " + db_message(db_);
        return std::nullopt;
    }
    for (int col : {0, 3, 4, 6}) {
        if (!column_is_int(q.get(), col)) {
            error = "content.db war_def has a column of the wrong storage class";
            return std::nullopt;
        }
    }
    for (int col : {1, 2, 5, 7}) {
        if (!column_is_text(q.get(), col)) {
            error = "content.db war_def has a column of the wrong storage class";
            return std::nullopt;
        }
    }
    WarDef out;
    out.guid = sqlite3_column_int64(q.get(), 0);
    out.name = column_text(q.get(), 1);
    out.display_name = column_text(q.get(), 2);
    out.war_type = static_cast<int32_t>(sqlite3_column_int64(q.get(), 3));
    out.cooldown_duration_seconds = sqlite3_column_int64(q.get(), 4);
    out.apply_cooldown_to = column_text(q.get(), 5);
    out.victory_point_table_guid = sqlite3_column_int64(q.get(), 6);
    if (!parse_phase_guid_list(column_text(q.get(), 7), out.phase_guids)) {
        error = "content.db war_def phase_guids is malformed";
        return std::nullopt;
    }
    return out;
}

std::optional<WarPhaseDef> ContentDb::war_phase(int64_t guid, std::string& error) const {
    error.clear();
    if (!has_war_table(db_, "war_phase", error)) return std::nullopt;
    Stmt q(db_, "SELECT guid, name, display_name, duration_ms, completion_condition, flagged_against_each_other, flagged_in_node_zois, "
                "can_surrender, surrender_available_seconds_after_start, victory_point_table_guid, use_parent_victory_point_table, "
                "use_global_constant_victory_point_table FROM war_phase WHERE guid = ?1");
    if (!q.ok()) {
        error = "content.db war_phase query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_bind_int64(q.get(), 1, guid);
    const int step = sqlite3_step(q.get());
    if (step == SQLITE_DONE) return std::nullopt;
    if (step != SQLITE_ROW) {
        error = "content.db war_phase query failed: " + db_message(db_);
        return std::nullopt;
    }
    for (int col : {0, 3, 5, 6, 7, 8, 9, 10, 11}) {
        if (!column_is_int(q.get(), col)) {
            error = "content.db war_phase has a column of the wrong storage class";
            return std::nullopt;
        }
    }
    for (int col : {1, 2, 4}) {
        if (!column_is_text(q.get(), col)) {
            error = "content.db war_phase has a column of the wrong storage class";
            return std::nullopt;
        }
    }
    const int64_t dur_ms = sqlite3_column_int64(q.get(), 3);
    if (dur_ms < 0) {
        error = "content.db war_phase has negative duration_ms";
        return std::nullopt;
    }
    WarPhaseDef out;
    out.guid = sqlite3_column_int64(q.get(), 0);
    out.name = column_text(q.get(), 1);
    out.display_name = column_text(q.get(), 2);
    out.duration_ms = dur_ms;
    out.completion_condition = column_text(q.get(), 4);
    out.flagged_against_each_other = sqlite3_column_int64(q.get(), 5) != 0;
    out.flagged_in_node_zois = sqlite3_column_int64(q.get(), 6) != 0;
    out.can_surrender = sqlite3_column_int64(q.get(), 7) != 0;
    out.surrender_available_seconds_after_start = sqlite3_column_int64(q.get(), 8);
    out.victory_point_table_guid = sqlite3_column_int64(q.get(), 9);
    out.use_parent_victory_point_table = sqlite3_column_int64(q.get(), 10) != 0;
    out.use_global_constant_victory_point_table = sqlite3_column_int64(q.get(), 11) != 0;
    return out;
}

std::vector<WarPhaseDef> ContentDb::war_phases(int64_t war_guid, std::string& error) const {
    std::vector<WarPhaseDef> out;
    const auto def = war_def(war_guid, error);
    if (!def || !error.empty()) return out;
    for (int64_t pguid : def->phase_guids) {
        auto phase = war_phase(pguid, error);
        if (!error.empty()) {
            out.clear();
            return out;
        }
        if (!phase) {
            error = "content.db war_def references missing war_phase " + std::to_string(pguid);
            out.clear();
            return out;
        }
        out.push_back(std::move(*phase));
    }
    return out;
}

std::optional<VictoryPointTable> ContentDb::victory_point_table(int64_t guid, std::string& error) const {
    error.clear();
    if (!has_war_table(db_, "victory_point_table", error)) return std::nullopt;
    Stmt q(db_, "SELECT guid, name, kill_value FROM victory_point_table WHERE guid = ?1");
    if (!q.ok()) {
        error = "content.db victory_point_table query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_bind_int64(q.get(), 1, guid);
    const int step = sqlite3_step(q.get());
    if (step == SQLITE_DONE) return std::nullopt;
    if (step != SQLITE_ROW) {
        error = "content.db victory_point_table query failed: " + db_message(db_);
        return std::nullopt;
    }
    if (!column_is_int(q.get(), 0) || !column_is_text(q.get(), 1) || !column_is_int(q.get(), 2)) {
        error = "content.db victory_point_table has a column of the wrong storage class";
        return std::nullopt;
    }
    VictoryPointTable out;
    out.guid = sqlite3_column_int64(q.get(), 0);
    out.name = column_text(q.get(), 1);
    out.kill_value = static_cast<int32_t>(sqlite3_column_int64(q.get(), 2));
    return out;
}

std::optional<ItemUseWar> ContentDb::item_war(int64_t item_guid, std::string& error) const {
    error.clear();
    if (!has_war_table(db_, "item_use_war", error)) return std::nullopt;
    Stmt q(db_, "SELECT item_guid, war_record_id, war_record_v2_id FROM item_use_war WHERE item_guid = ?1");
    if (!q.ok()) {
        error = "content.db item_use_war query failed: " + db_message(db_);
        return std::nullopt;
    }
    sqlite3_bind_int64(q.get(), 1, item_guid);
    const int step = sqlite3_step(q.get());
    if (step == SQLITE_DONE) return std::nullopt;
    if (step != SQLITE_ROW) {
        error = "content.db item_use_war query failed: " + db_message(db_);
        return std::nullopt;
    }
    if (!column_is_int(q.get(), 0) || !column_is_int(q.get(), 1) || !column_is_int(q.get(), 2)) {
        error = "content.db item_use_war has a column of the wrong storage class";
        return std::nullopt;
    }
    ItemUseWar out;
    out.item_guid = sqlite3_column_int64(q.get(), 0);
    out.war_record_id = sqlite3_column_int64(q.get(), 1);
    out.war_record_v2_id = sqlite3_column_int64(q.get(), 2);
    return out;
}

}  // namespace aoc::worldd::content
