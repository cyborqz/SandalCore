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
//    answers      the hits `FISH_Hit_ProblemSolved` / `_ProblemFailed` and the reel hits of the five FISHING_PLAYER_* abilities: which answer solves which move (the requirement texts), what a right
//                 answer takes off the fish (the hit's Health stat mod, read as a line in the Power stat) and off the line (the hit's strain removals and its recursive hits'), what a wrong one adds
//    kill tables  `record`s named Sport_Fishing_Fish_Loot_<species>_<size> (the fish Blueprint's SizedBasedOnKillRewardTable of each size), the catch's experience Sport_Fishing_Fish_CatchXP
//    the ground   `npc_set` named Sport_Fishing_Fresh_Water_Riverlands: its first member's instance (the respawn time), its `npc_area` (how many grounds at once) and the area's
//                 `npc_area_circle` rows, and the set's `npc_placement` under the world spawn Sport_Fishing_Fresh_Water (the circles are relative to it)
// ============================================================================
#include "sportfish/data.h"

#include <nlohmann/json.hpp>
#include <sqlite3.h>
#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <regex>
#include <set>

namespace aoc::worldd::sportfish {

namespace {

// The fish Blueprint's size settings name these records (read from the fish Blueprint, which content.db does not hold): the stat list of each size and its hook reward table.
constexpr int64_t kSizeStatList[kSizes] = {6064634501181931520ll, 6064634501182455809ll, 6064634501182849026ll};
constexpr int64_t kHookXpTable[kSizes] = {6064634618853720064ll, 6064634618859028481ll, 6064634618859356162ll};
constexpr int64_t kStatHealth = 108986352686712ll;               // Health
constexpr int64_t kStatHealthRegeneration = 109343399171806ll;   // HealthRegeneration
constexpr const char* kSpawnTable = "Sport_Fishing_Spawn_Table_Freshwater_01";
constexpr const char* kGroundSet = "Sport_Fishing_Fresh_Water_Riverlands";
constexpr const char* kGroundSpawn = "Sport_Fishing_Fresh_Water";   // the world spawn that places the ground set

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

/// The Fishing experience a reward table's `ExperienceRewards` hold (the profession's own lines).
int64_t fishing_xp_of(const nlohmann::json& table, int64_t fishing) {
    int64_t sum = 0;
    if (!table.is_object() || !table.contains("RewardDefContainers")) return 0;
    for (const auto& c : table["RewardDefContainers"]) {
        for (const auto& r : c.value("Rewards", nlohmann::json::array())) {
            for (const auto& x : r.value("ExperienceRewards", nlohmann::json::array())) {
                if (x.value("ExperienceType", std::string()) == "EExperienceContextType::Profession" && x.contains("ProfessionsId") && x["ProfessionsId"].value("Guid", int64_t(0)) == fishing) {
                    sum += static_cast<int64_t>(number_of(x["ExperienceValue"]));
                }
            }
        }
    }
    return sum;
}

/// A hit's stat mod expression, evaluated as a line in Power: numbers, + - * /, parentheses, and `GetStat(GetSource(), $#n:<power guid>$)` as the variable.  (The data's formulas are of this shape;
/// anything else fails the load rather than being guessed.)
class PowerExpr {
public:
    PowerExpr(const std::string& text, int64_t power_stat, double power) : power_(power) {
        static const std::regex stat(R"(GetStat\(GetSource\(\),\s*\$#\d+:(\d+)\$\))");
        std::string out;
        size_t last = 0;
        for (auto it = std::sregex_iterator(text.begin(), text.end(), stat); it != std::sregex_iterator(); ++it) {
            out += text.substr(last, static_cast<size_t>(it->position()) - last);
            if (std::stoll((*it)[1].str()) != power_stat) ok_ = false;
            out += "P";
            last = static_cast<size_t>(it->position() + it->length());
        }
        out += text.substr(last);
        for (const char c : out) {
            if (c != ' ' && c != '\t' && c != '\r' && c != '\n') s_ += c;
        }
    }
    bool eval(double& out) {
        if (!ok_) return false;
        pos_ = 0;
        out = sum();
        return ok_ && pos_ == s_.size() && std::isfinite(out);
    }

private:
    double sum() {
        double v = product();
        while (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) {
            const char op = s_[pos_++];
            const double r = product();
            v = op == '+' ? v + r : v - r;
        }
        return v;
    }
    double product() {
        double v = factor();
        while (pos_ < s_.size() && (s_[pos_] == '*' || s_[pos_] == '/')) {
            const char op = s_[pos_++];
            const double r = factor();
            if (op == '/' && r == 0) ok_ = false;
            else v = op == '*' ? v * r : v / r;
        }
        return v;
    }
    double factor() {
        if (pos_ >= s_.size()) {
            ok_ = false;
            return 0;
        }
        if (s_[pos_] == '-') {
            ++pos_;
            return -factor();
        }
        if (s_[pos_] == '(') {
            ++pos_;
            const double v = sum();
            if (pos_ < s_.size() && s_[pos_] == ')') ++pos_;
            else ok_ = false;
            return v;
        }
        if (s_[pos_] == 'P') {
            ++pos_;
            return power_;
        }
        const char* start = s_.c_str() + pos_;
        char* end = nullptr;
        const double v = std::strtod(start, &end);
        if (end == start) {
            ok_ = false;
            return 0;
        }
        pos_ += static_cast<size_t>(end - start);
        return v;
    }
    std::string s_;
    double      power_ = 0;
    size_t      pos_ = 0;
    bool        ok_ = true;
};

/// The text of an ab_expr by id ("" for none).
std::string expr_text(sqlite3* db, int64_t id) {
    if (id == 0) return std::string();
    Stmt q(db, "SELECT text FROM ab_expr WHERE id = ?1");
    if (!q.ok()) return std::string();
    sqlite3_bind_int64(q.s, 1, id);
    return sqlite3_step(q.s) == SQLITE_ROW ? text_of(q.s, 0) : std::string();
}

struct HitInfo {
    bool           found = false;
    int64_t        guid = 0;
    std::string    requirement;
    nlohmann::json extra;
};

constexpr const char* kHitByName = "SELECT guid, requirement_expr, extra FROM ab_hit WHERE name = ?1";
constexpr const char* kHitByGuid = "SELECT guid, requirement_expr, extra FROM ab_hit WHERE guid = ?1";

HitInfo hit_of(sqlite3* db, const char* sql, const std::string& name, int64_t guid) {
    HitInfo h;
    Stmt q(db, sql);
    if (!q.ok()) return h;
    if (!name.empty()) sqlite3_bind_text(q.s, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    else sqlite3_bind_int64(q.s, 1, guid);
    if (sqlite3_step(q.s) != SQLITE_ROW) return h;
    h.found = true;
    h.guid = sqlite3_column_int64(q.s, 0);
    h.requirement = expr_text(db, sqlite3_column_int64(q.s, 1));
    h.extra = nlohmann::json::parse(text_of(q.s, 2), nullptr, false);
    return h;
}

/// The FISH_Strain stacks a hit takes off the line, by FishSize (1..3 are the stack counts of sizes Small..Large): its own EffectsToRemoveIds and MaxNumEffectsToRemove, plus each recursive hit's
/// for the sizes its requirement names (`GetBlackboardInt(GetTarget(), "FishSize") == n`; none named: every size).
void strain_removals(sqlite3* db, const HitInfo& hit, int removed[kSizes]) {
    const auto removes_strain = [](const nlohmann::json& extra) {
        if (!extra.is_object() || !extra.contains("EffectsToRemoveIds") || !extra["EffectsToRemoveIds"].is_array()) return 0;
        for (const auto& g : extra["EffectsToRemoveIds"]) {
            if (g.is_number() && g.get<int64_t>() == kGuidStrain) return std::max(0, extra.value("MaxNumEffectsToRemove", 0));
        }
        return 0;
    };
    const int own = removes_strain(hit.extra);
    for (int z = 0; z < kSizes; ++z) removed[z] += own;
    Stmt q(db, "SELECT child_hit_guid FROM ab_hit_recursive WHERE hit_guid = ?1 ORDER BY ord");
    if (!q.ok()) return;
    sqlite3_bind_int64(q.s, 1, hit.guid);
    std::vector<int64_t> children;
    while (sqlite3_step(q.s) == SQLITE_ROW) children.push_back(sqlite3_column_int64(q.s, 0));
    static const std::regex size_is(R"(FishSize"\)\s*==\s*(\d))");
    for (const int64_t child : children) {
        const HitInfo c = hit_of(db, kHitByGuid, std::string(), child);
        const int n = c.found ? removes_strain(c.extra) : 0;
        if (n <= 0) continue;
        bool any = false;
        for (auto it = std::sregex_iterator(c.requirement.begin(), c.requirement.end(), size_is); it != std::sregex_iterator(); ++it) {
            const int v = std::stoi((*it)[1].str());
            if (v >= 1 && v <= kSizes) {
                removed[v - 1] += n;
                any = true;
            }
        }
        if (!any && c.requirement.empty()) {
            for (int z = 0; z < kSizes; ++z) removed[z] += n;
        }
    }
}

/// The five answers: see the file's head.  False, with `error`, for data that does not read as that.
bool load_answers(sqlite3* db, Data& out, std::string& error) {
    const HitInfo solved = hit_of(db, kHitByName, "FISH_Hit_ProblemSolved", 0);
    const HitInfo failed = hit_of(db, kHitByName, "FISH_Hit_ProblemFailed", 0);
    if (!solved.found || !failed.found || solved.requirement.empty() || failed.requirement.empty()) {
        error = "content.db has no FISH_Hit_ProblemSolved / FISH_Hit_ProblemFailed";
        return false;
    }
    // the answers: the abilities the failed hit names, in the order it first names them
    static const std::regex using_ability(R"(IsUsingAbility\(GetInstigator\(\),\s*\$#\d+:(\d+)\$\))");
    std::vector<int64_t> abilities;
    for (auto it = std::sregex_iterator(failed.requirement.begin(), failed.requirement.end(), using_ability); it != std::sregex_iterator(); ++it) {
        const int64_t g = std::stoll((*it)[1].str());
        if (std::find(abilities.begin(), abilities.end(), g) == abilities.end()) abilities.push_back(g);
    }
    if (abilities.size() != 5) {
        error = "the failed-answer hit does not name five answers";
        return false;
    }
    const auto move_of_problem = [&](int64_t problem) {
        for (int m = 0; m < 5; ++m) {
            if (kMoves[m].problem == problem) return m;
        }
        return -1;
    };
    // which move each answer solves: the solved hit's (ability, problem) pairs, and for the answers it does not list, their own reel hit's requirement (the target holds the problem)
    std::map<int64_t, std::pair<int, HitInfo>> solves;
    static const std::regex pair_re(R"(IsUsingAbility\(GetInstigator\(\),\s*\$#\d+:(\d+)\$\)\s*&&\s*GetEffectCount\(GetTarget\(\),\s*\$#\d+:(\d+)\$\)\s*>=\s*1)");
    for (auto it = std::sregex_iterator(solved.requirement.begin(), solved.requirement.end(), pair_re); it != std::sregex_iterator(); ++it) {
        const int m = move_of_problem(std::stoll((*it)[2].str()));
        if (m >= 0) solves[std::stoll((*it)[1].str())] = {m, solved};
    }
    static const std::regex alone_re(R"(^\s*GetEffectCount\(GetTarget\(\),\s*\$#\d+:(\d+)\$\)\s*>=\s*1\s*$)");
    for (const int64_t a : abilities) {
        if (solves.count(a)) continue;
        Stmt q(db, "SELECT hit_guid FROM ab_ability_hit WHERE ability_guid = ?1 ORDER BY key");
        if (!q.ok()) continue;
        sqlite3_bind_int64(q.s, 1, a);
        std::vector<int64_t> hits;
        while (sqlite3_step(q.s) == SQLITE_ROW) hits.push_back(sqlite3_column_int64(q.s, 0));
        for (const int64_t h : hits) {
            if (h == failed.guid) continue;
            const HitInfo info = hit_of(db, kHitByGuid, std::string(), h);
            std::smatch m;
            if (info.found && std::regex_match(info.requirement, m, alone_re)) {
                const int move = move_of_problem(std::stoll(m[1].str()));
                if (move >= 0) solves[a] = {move, info};
            }
        }
    }
    std::set<int> moves_solved;
    for (const int64_t a : abilities) {
        const auto it = solves.find(a);
        if (it == solves.end()) {
            error = "an answer of the line solves no move in the data";
            return false;
        }
        if (!moves_solved.insert(it->second.first).second) {
            error = "two answers solve the same move in the data";
            return false;
        }
        Answer ans;
        ans.ability = a;
        ans.move = it->second.first;
        ans.hit = it->second.second.guid;
        {
            Stmt q(db, "SELECT display_name FROM ab_ability WHERE guid = ?1");
            if (q.ok()) {
                sqlite3_bind_int64(q.s, 1, a);
                if (sqlite3_step(q.s) == SQLITE_ROW) ans.name = text_of(q.s, 0);
            }
        }
        std::string damage_text;
        {
            Stmt q(db, "SELECT x.text FROM ab_mod m JOIN ab_expr x ON x.id = m.value_expr WHERE m.owner_kind = 'hit' AND m.owner_guid = ?1 AND m.stat_name = 'Health' ORDER BY m.ord LIMIT 1");
            if (q.ok()) {
                sqlite3_bind_int64(q.s, 1, ans.hit);
                if (sqlite3_step(q.s) == SQLITE_ROW) damage_text = text_of(q.s, 0);
            }
        }
        double at0 = 0, at1 = 0, at2 = 0;
        PowerExpr e0(damage_text, kGuidPowerStat, 0), e1(damage_text, kGuidPowerStat, 1), e2(damage_text, kGuidPowerStat, 2);
        if (damage_text.empty() || !e0.eval(at0) || !e1.eval(at1) || !e2.eval(at2) || std::fabs((at2 - at1) - (at1 - at0)) > 1e-9) {
            error = "the damage of the answer " + ans.name + " is no line in the Power stat: " + damage_text;
            return false;
        }
        ans.damage_base = -at0;   // a loss: the stat mod is negative
        ans.damage_per_power = -(at1 - at0);
        if (!(ans.damage_base >= 0) || !(ans.damage_per_power >= 0)) {
            error = "the damage of the answer " + ans.name + " is not a loss of Health: " + damage_text;
            return false;
        }
        strain_removals(db, it->second.second, ans.strain_removed);
        if (ans.strain_removed[0] < 1) {
            error = "the answer " + ans.name + " takes no strain off the line in the data";
            return false;
        }
        out.answers.push_back(std::move(ans));
    }
    // a wrong answer: FISH_Strain, as many stacks as the fish's size (the blackboard's FishSize: 1, 2, 3)
    {
        Stmt q(db, "SELECT stack_count_expr FROM ab_hit_effect WHERE hit_guid = ?1 AND effect_guid = ?2");
        bool ok = false;
        if (q.ok()) {
            sqlite3_bind_int64(q.s, 1, failed.guid);
            sqlite3_bind_int64(q.s, 2, kGuidStrain);
            if (sqlite3_step(q.s) == SQLITE_ROW) ok = expr_text(db, sqlite3_column_int64(q.s, 0)).find("\"FishSize\"") != std::string::npos;
        }
        if (!ok) {
            error = "the failed-answer hit does not add FISH_Strain by the fish's size";
            return false;
        }
        for (int z = 0; z < kSizes; ++z) out.strain_added[z] = z + 1;
    }
    // the stun: FISH_Cautious's duration
    {
        Stmt q(db, "SELECT duration_expr FROM ab_effect WHERE guid = ?1");
        if (q.ok()) {
            sqlite3_bind_int64(q.s, 1, kGuidCautious);
            if (sqlite3_step(q.s) == SQLITE_ROW) out.stun_seconds = std::atof(expr_text(db, sqlite3_column_int64(q.s, 0)).c_str());
        }
        if (!(out.stun_seconds > 0)) {
            error = "content.db has no duration for FISH_Cautious";
            return false;
        }
    }
    // the Power stat's base: a coefficient of the Fishing level
    {
        Stmt q(db, "SELECT base_expr FROM stat_def WHERE guid = ?1");
        std::string base;
        if (q.ok()) {
            sqlite3_bind_int64(q.s, 1, kGuidPowerStat);
            if (sqlite3_step(q.s) == SQLITE_ROW) base = text_of(q.s, 0);
        }
        static const std::regex level_re(R"(([0-9.]+)\s*\*\s*GetPlayerProfessionLevel)");
        std::smatch m;
        if (!std::regex_search(base, m, level_re)) {
            error = "the Power stat's base is not a coefficient of the Fishing level";
            return false;
        }
        out.power_per_level = std::atof(m[1].str().c_str());
    }
    return true;
}

}  // namespace

std::string Species::archetype() const {
    const size_t dot = blueprint.rfind('.');
    const std::string package = dot == std::string::npos ? blueprint : blueprint.substr(0, dot);
    const size_t slash = package.rfind('/');
    const std::string leaf_name = slash == std::string::npos ? package : package.substr(slash + 1);
    return package + ".Default__" + leaf_name + "_C";
}

const Answer* Data::answer(int64_t ability) const {
    for (const Answer& a : answers) {
        if (a.ability == ability) return &a;
    }
    return nullptr;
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
        st.hook_xp = fishing_xp_of(table, out.fishing);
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

    // the answers to the moves, the stun, the Power stat
    if (!load_answers(db, out, error)) return std::nullopt;

    // the kill tables of each species and size, and the catch's experience
    for (Species& s : out.species) {
        for (int z = 0; z < kSizes; ++z) {
            Stmt q(db, "SELECT guid FROM record WHERE name = ?1");
            const std::string name = "Sport_Fishing_Fish_Loot_" + s.leaf + "_" + kSizeNames[z];
            if (q.ok()) {
                sqlite3_bind_text(q.s, 1, name.c_str(), -1, SQLITE_TRANSIENT);
                if (sqlite3_step(q.s) == SQLITE_ROW) s.kill_table[z] = sqlite3_column_int64(q.s, 0);
            }
            if (!s.kill_table[z]) {
                error = "content.db has no kill reward table " + name;
                return std::nullopt;
            }
        }
    }
    {
        const nlohmann::json t = record_json(db, kByName, "Sport_Fishing_Fish_CatchXP", 0, true);
        Stmt q(db, "SELECT guid FROM record WHERE name = ?1");
        if (q.ok()) {
            sqlite3_bind_text(q.s, 1, "Sport_Fishing_Fish_CatchXP", -1, SQLITE_STATIC);
            if (sqlite3_step(q.s) == SQLITE_ROW) out.catch_xp_table = sqlite3_column_int64(q.s, 0);
        }
        out.catch_xp = fishing_xp_of(t, out.fishing);
        if (t.is_discarded() || !out.catch_xp_table || out.catch_xp <= 0) {
            error = "content.db has no Fishing experience in Sport_Fishing_Fish_CatchXP";
            return std::nullopt;
        }
    }

    // the ground: the set, its first member's instance (the respawn time), and the set's area
    int64_t area_guid = 0;
    {
        Stmt q(db, "SELECT s.guid, m.instance_guid, i.respawn_time, s.area_guid FROM npc_set s JOIN npc_set_member m ON m.set_guid = s.guid JOIN npc_instance i ON i.guid = m.instance_guid WHERE s.name = ?1 ORDER BY m.key LIMIT 1");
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
        out.ground.respawn_seconds = sqlite3_column_double(q.s, 2);
        area_guid = sqlite3_column_int64(q.s, 3);
        if (!(out.ground.respawn_seconds > 0)) {
            error = "the fishing ground's instance has no respawn time";
            return std::nullopt;
        }
    }
    // the area: how many grounds at once, and the circles they stand in (relative to the set's placement)
    GroundArea& area = out.ground.area;
    {
        Stmt q(db, "SELECT guid, min_spawns, max_spawns FROM npc_area WHERE guid = ?1");
        if (!q.ok() || area_guid == 0) {
            error = std::string("content.db has no population area for ") + kGroundSet;
            return std::nullopt;
        }
        sqlite3_bind_int64(q.s, 1, area_guid);
        if (sqlite3_step(q.s) != SQLITE_ROW) {
            error = std::string("content.db has no population area ") + std::to_string(area_guid) + " for " + kGroundSet;
            return std::nullopt;
        }
        area.guid = sqlite3_column_int64(q.s, 0);
        area.min_spawns = sqlite3_column_int(q.s, 1);
        area.max_spawns = sqlite3_column_int(q.s, 2);
    }
    {
        Stmt q(db, "SELECT ord, x, y, z, extent, weight, max_spawns FROM npc_area_circle WHERE area_guid = ?1 ORDER BY ord");
        if (!q.ok()) {
            error = "content.db has no npc_area_circle table";
            return std::nullopt;
        }
        sqlite3_bind_int64(q.s, 1, area.guid);
        while (sqlite3_step(q.s) == SQLITE_ROW) {
            AreaCircle c;
            c.ord = sqlite3_column_int(q.s, 0);
            c.x = sqlite3_column_double(q.s, 1);
            c.y = sqlite3_column_double(q.s, 2);
            c.z = sqlite3_column_double(q.s, 3);
            c.extent = sqlite3_column_double(q.s, 4);
            c.weight = sqlite3_column_double(q.s, 5);
            c.max_spawns = sqlite3_column_int64(q.s, 6);
            area.circles.push_back(c);
        }
        if (area.circles.empty()) {
            error = std::string("the population area of ") + kGroundSet + " has no circle in content.db";
            return std::nullopt;
        }
    }
    {
        Stmt q(db, "SELECT p.spawn_guid, p.key, p.x, p.y, p.z FROM npc_placement p JOIN npc_world_spawn w ON w.guid = p.spawn_guid WHERE p.set_guid = ?1 AND w.name = ?2 ORDER BY p.key LIMIT 1");
        if (!q.ok()) {
            error = "content.db has no npc_placement table";
            return std::nullopt;
        }
        sqlite3_bind_int64(q.s, 1, out.ground.set);
        sqlite3_bind_text(q.s, 2, kGroundSpawn, -1, SQLITE_STATIC);
        if (sqlite3_step(q.s) != SQLITE_ROW) {
            error = std::string("content.db has no placement of ") + kGroundSet + " in the world spawn " + kGroundSpawn;
            return std::nullopt;
        }
        area.spawn = sqlite3_column_int64(q.s, 0);
        area.placement_key = sqlite3_column_int64(q.s, 1);
        area.x = sqlite3_column_double(q.s, 2);
        area.y = sqlite3_column_double(q.s, 3);
        area.z = sqlite3_column_double(q.s, 4);
    }
    return out;
}

}  // namespace aoc::worldd::sportfish
