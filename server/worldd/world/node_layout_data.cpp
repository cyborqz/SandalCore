// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/node_layout_data.cpp (see node_layout_data.h)
// ============================================================================
#include "world/node_layout_data.h"

#include "world/node_buildings.h"

#include <nlohmann/json.hpp>
#include <sqlite3.h>
#include <zlib.h>

#include <cmath>
#include <set>

namespace aoc::worldd::world {

namespace {

struct Stmt {
    sqlite3_stmt* s = nullptr;
    ~Stmt() {
        if (s) sqlite3_finalize(s);
    }
};

bool bit(int64_t mask, int n) { return n >= 0 && n < 63 && ((mask >> n) & 1) != 0; }

/// The scaffolds of the building sites: the Blueprints of this folder (ServiceBuilding_Scaffolding, _1Wide, _Small, _VerySmall) are the actors the game's server opens at a plot under construction.
constexpr const char* kScaffoldFolder = "/Game/DesignAssets/Node/ServiceBuildings/ServiceBuilding_Scaffolding";

/// A record's data as text: gzip-inflated (capped at 1 MB) or as it is; empty when it cannot be read.
std::string record_text(sqlite3_stmt* q) {
    constexpr size_t kMax = 1024 * 1024;
    const void* blob = sqlite3_column_blob(q, 0);
    const int n = sqlite3_column_bytes(q, 0);
    if (!blob || n <= 0) return {};
    const auto* bytes = static_cast<const uint8_t*>(blob);
    if (n < 2 || bytes[0] != 0x1fu || bytes[1] != 0x8bu) return n > static_cast<int>(kMax) ? std::string() : std::string(reinterpret_cast<const char*>(bytes), static_cast<size_t>(n));
    z_stream zs{};
    zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(bytes));
    zs.avail_in = static_cast<uInt>(n);
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) return {};
    std::string out;
    uint8_t chunk[16384];
    int rc = Z_OK;
    while (rc == Z_OK) {
        zs.next_out = chunk;
        zs.avail_out = static_cast<uInt>(sizeof(chunk));
        rc = inflate(&zs, Z_NO_FLUSH);
        const size_t produced = sizeof(chunk) - zs.avail_out;
        if (out.size() + produced > kMax) {
            inflateEnd(&zs);
            return {};
        }
        out.append(reinterpret_cast<const char*>(chunk), produced);
        if (rc == Z_OK && zs.avail_in == 0 && produced == 0) break;
    }
    inflateEnd(&zs);
    return rc == Z_STREAM_END ? out : std::string();
}

double number_of(const nlohmann::json& o, const char* key, double fallback) { return o.contains(key) && o[key].is_number() ? o[key].get<double>() : fallback; }

/// FQuat's heading about Z, in degrees.
double yaw_of(double x, double y, double z, double w) { return std::atan2(2.0 * (w * z + x * y), 1.0 - 2.0 * (y * y + z * z)) * 180.0 / 3.14159265358979323846; }

}  // namespace

std::unique_ptr<NodeLayoutData> NodeLayoutData::load(const std::string& path, std::string& error) {
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        error = "cannot open " + path + ": " + (db ? sqlite3_errmsg(db) : "out of memory");
        if (db) sqlite3_close(db);
        return nullptr;
    }
    struct Closer {
        sqlite3* db;
        ~Closer() { sqlite3_close(db); }
    } closer{db};
    auto out = std::unique_ptr<NodeLayoutData>(new NodeLayoutData());

    const auto prepare = [&](Stmt& st, const char* sql, const char* what) {
        if (sqlite3_prepare_v2(db, sql, -1, &st.s, nullptr) == SQLITE_OK) return true;
        error = path + ": " + what + " cannot be read (" + sqlite3_errmsg(db) + "): it was built by a contentc before version 12";
        return false;
    };
// Cyb captures, C.O.A code

    {   // the props of each layout
        Stmt st;
        if (!prepare(st, "SELECT layout_guid, idx, asset_set_guid, qx, qy, qz, qw, tx, ty, tz, sx, sy, sz FROM node_layout_prop ORDER BY layout_guid, idx", "the layout props")) return nullptr;
        while (sqlite3_step(st.s) == SQLITE_ROW) {
            Prop p;
            const int64_t layout = sqlite3_column_int64(st.s, 0);
            p.idx = sqlite3_column_int(st.s, 1);
            p.asset_set = sqlite3_column_int64(st.s, 2);
            double qx = sqlite3_column_double(st.s, 3), qy = sqlite3_column_double(st.s, 4), qz = sqlite3_column_double(st.s, 5), qw = sqlite3_column_double(st.s, 6);
            if (qw < 0) {   // FQuat::NetSerialize saves the quaternion with W >= 0 (the sign of a rotation is free): the client derives W
                qx = -qx;
                qy = -qy;
                qz = -qz;
            }
            p.item.rotation = repl::Quat{qx, qy, qz};
            p.item.translation = repl::Vec3d{sqlite3_column_double(st.s, 7), sqlite3_column_double(st.s, 8), sqlite3_column_double(st.s, 9)};
            p.item.scale = repl::Vec3d{sqlite3_column_double(st.s, 10), sqlite3_column_double(st.s, 11), sqlite3_column_double(st.s, 12)};
            p.item.asset_set = p.asset_set;
            p.at = Xf{qx, qy, qz, std::fabs(qw), p.item.translation.x, p.item.translation.y, p.item.translation.z, p.item.scale.x, p.item.scale.y, p.item.scale.z};
            out->props_[layout].push_back(std::move(p));
        }
    }
    {   // the definitions of each asset set
        Stmt st;
        if (!prepare(st, "SELECT set_guid, def_guid, qx, qy, qz, qw, tx, ty, tz, sx, sy, sz FROM node_asset_set_member ORDER BY set_guid, ord", "the asset set members")) return nullptr;
        while (sqlite3_step(st.s) == SQLITE_ROW) {
            const int64_t set = sqlite3_column_int64(st.s, 0);
            out->members_[set].push_back(sqlite3_column_int64(st.s, 1));
            Xf at;
            at.qx = sqlite3_column_double(st.s, 2);
            at.qy = sqlite3_column_double(st.s, 3);
            at.qz = sqlite3_column_double(st.s, 4);
            at.qw = sqlite3_column_double(st.s, 5);
            at.tx = sqlite3_column_double(st.s, 6);
            at.ty = sqlite3_column_double(st.s, 7);
            at.tz = sqlite3_column_double(st.s, 8);
            at.sx = sqlite3_column_double(st.s, 9);
            at.sy = sqlite3_column_double(st.s, 10);
            at.sz = sqlite3_column_double(st.s, 11);
            out->member_at_[set].push_back(at);
        }
    }
    {   // the sets with no member are in the data too (they are never valid): nothing to keep
        Stmt st;
        if (!prepare(st, "SELECT guid, level_min, level_max, all_biomes, cultures, node_types, seasons, biomes FROM node_asset_def", "the asset definitions")) return nullptr;
        while (sqlite3_step(st.s) == SQLITE_ROW) {
            Def d;
            const int64_t guid = sqlite3_column_int64(st.s, 0);
            d.level_min = sqlite3_column_int(st.s, 1);
            d.level_max = sqlite3_column_int(st.s, 2);
            d.all_biomes = sqlite3_column_int(st.s, 3) != 0;
            d.cultures = sqlite3_column_int64(st.s, 4);
            d.node_types = sqlite3_column_int64(st.s, 5);
            d.seasons = sqlite3_column_int64(st.s, 6);
            d.biomes = sqlite3_column_int64(st.s, 7);
            out->defs_[guid] = d;
        }
    }
    {   // the buildings' asset sets by state
        Stmt st;
        if (!prepare(st, "SELECT guid, asset_sets_guid FROM building", "the buildings")) return nullptr;
        while (sqlite3_step(st.s) == SQLITE_ROW) out->building_sets_[sqlite3_column_int64(st.s, 0)] = sqlite3_column_int64(st.s, 1);
    }
    {
        Stmt st;
        if (!prepare(st, "SELECT sets_guid, state, asset_set_guid FROM building_asset_state ORDER BY sets_guid, state, ord", "the buildings' asset sets by state")) return nullptr;
        while (sqlite3_step(st.s) == SQLITE_ROW) {
            out->state_sets_[{sqlite3_column_int64(st.s, 0), sqlite3_column_int(st.s, 1)}].push_back(sqlite3_column_int64(st.s, 2));
        }
    }
    if (out->props_.empty() || out->defs_.empty()) {
        error = path + ": no layout props or asset definitions (it was built by a contentc before version 12)";
        return nullptr;
    }
    {   // the scaffolds a building under construction shows: the definitions that the asset sets of that state list hold them in their ContainedAssets (not a typed table: the record's data)
        std::set<int64_t> wanted;
        for (const auto& [key, sets] : out->state_sets_) {
            if (key.second != world::kPlotUnderConstruction) continue;
            for (const int64_t set : sets) {
                const auto m = out->members_.find(set);
                if (m != out->members_.end()) wanted.insert(m->second.begin(), m->second.end());
            }
        }
        Stmt st;
        if (sqlite3_prepare_v2(db, "SELECT data FROM record WHERE guid = ?", -1, &st.s, nullptr) == SQLITE_OK) {   // (a file with no record table has no scaffolds: no site stands)
            for (const int64_t def : wanted) {
                sqlite3_reset(st.s);
                sqlite3_bind_int64(st.s, 1, def);
                if (sqlite3_step(st.s) != SQLITE_ROW) continue;
                const nlohmann::json j = nlohmann::json::parse(record_text(st.s), nullptr, false);
                if (j.is_discarded() || !j.is_object() || !j.contains("ContainedAssets") || !j["ContainedAssets"].is_array()) continue;
                std::vector<Scaffold> found;
                for (const nlohmann::json& entry : j["ContainedAssets"]) {
                    if (!entry.is_object() || !entry.contains("Key") || !entry["Key"].is_string()) continue;
                    const std::string cls = entry["Key"].get<std::string>();
                    if (cls.rfind(kScaffoldFolder, 0) != 0) continue;
                    if (!entry.contains("Value") || !entry["Value"].is_object() || !entry["Value"].contains("InstanceData") || !entry["Value"]["InstanceData"].is_array()) continue;
                    for (const nlohmann::json& inst : entry["Value"]["InstanceData"]) {
                        if (!inst.is_object() || !inst.contains("Transform") || !inst["Transform"].is_object()) continue;
                        const nlohmann::json& tf = inst["Transform"];
                        Scaffold sc;
                        sc.path = cls;
                        if (tf.contains("Rotation") && tf["Rotation"].is_object()) {
                            sc.at.qx = number_of(tf["Rotation"], "X", 0);
                            sc.at.qy = number_of(tf["Rotation"], "Y", 0);
                            sc.at.qz = number_of(tf["Rotation"], "Z", 0);
                            sc.at.qw = number_of(tf["Rotation"], "W", 1);
                        }
                        if (tf.contains("Translation") && tf["Translation"].is_object()) {
                            sc.at.tx = number_of(tf["Translation"], "X", 0);
                            sc.at.ty = number_of(tf["Translation"], "Y", 0);
                            sc.at.tz = number_of(tf["Translation"], "Z", 0);
                        }
                        if (tf.contains("Scale3D") && tf["Scale3D"].is_object()) {
                            sc.at.sx = number_of(tf["Scale3D"], "X", 1);
                            sc.at.sy = number_of(tf["Scale3D"], "Y", 1);
                            sc.at.sz = number_of(tf["Scale3D"], "Z", 1);
                        }
                        found.push_back(std::move(sc));
                    }
                }
                if (!found.empty()) out->scaffolds_[def] = std::move(found);
            }
        }
    }
    return out;
}

bool NodeLayoutData::def_valid(const Def& d, const LayoutContext& c) const {
    if (c.level < d.level_min || c.level > d.level_max) return false;
    if (!bit(d.cultures, c.culture) || !bit(d.node_types, c.node_type) || !bit(d.seasons, c.season)) return false;
    if (c.biome >= 0 && !d.all_biomes && !bit(d.biomes, c.biome)) return false;
    return true;
}

bool NodeLayoutData::set_valid(int64_t asset_set, const LayoutContext& c) const {
    const auto m = members_.find(asset_set);
    if (m == members_.end()) return false;
    for (const int64_t def : m->second) {
        const auto d = defs_.find(def);
        if (d != defs_.end() && def_valid(d->second, c)) return true;
    }
    return false;
}

size_t NodeLayoutData::props_of(int64_t layout) const {
    const auto it = props_.find(layout);
    return it == props_.end() ? 0 : it->second.size();
}

std::vector<int64_t> NodeLayoutData::state_list_of(const PlotRow& row, uint8_t state) const {
    std::vector<int64_t> state_list;
    if (row.asset_sets == 0 || !row.replace_assets) {
        const auto b = building_sets_.find(row.building);
        if (b != building_sets_.end()) {
            const auto sets = state_sets_.find({b->second, state});
            if (sets != state_sets_.end()) state_list = sets->second;
        }
    }
    if (row.asset_sets != 0) {
        const auto sets = state_sets_.find({row.asset_sets, state});
        if (sets != state_sets_.end()) state_list.insert(state_list.end(), sets->second.begin(), sets->second.end());
    }
    return state_list;
}

std::vector<NodeLayoutData::SiteAsset> NodeLayoutData::site_assets(const PlotRow& row, uint8_t state, const LayoutContext& context) const {
    std::vector<SiteAsset> out;
    if (row.building == 0) return out;
    for (const int64_t set : state_list_of(row, state)) {
        const auto m = members_.find(set);
        const auto at = member_at_.find(set);
        if (m == members_.end() || at == member_at_.end()) continue;
        for (size_t i = 0; i < m->second.size() && i < at->second.size(); ++i) {   // the definitions of a set are alternatives: the first valid one is the set's
            const int64_t def = m->second[i];
            const auto d = defs_.find(def);
            if (d == defs_.end() || !def_valid(d->second, context)) continue;
            const auto found = scaffolds_.find(def);
            if (found != scaffolds_.end()) {
                const Xf& member = at->second[i];
                const double member_yaw = yaw_of(member.qx, member.qy, member.qz, member.qw);
                const double c = std::cos(member_yaw * 3.14159265358979323846 / 180.0), s = std::sin(member_yaw * 3.14159265358979323846 / 180.0);
                for (const Scaffold& sc : found->second) {
                    SiteAsset a;
                    a.path = sc.path;
                    a.asset_set = set;
                    a.def = def;
                    // the instance's place in the member's frame (its scale first), then the member's place in the plot's
                    const double ix = sc.at.tx * member.sx, iy = sc.at.ty * member.sy, iz = sc.at.tz * member.sz;
                    a.tx = member.tx + ix * c - iy * s;
                    a.ty = member.ty + ix * s + iy * c;
                    a.tz = member.tz + iz;
                    a.yaw = member_yaw + yaw_of(sc.at.qx, sc.at.qy, sc.at.qz, sc.at.qw);
                    a.sx = member.sx * sc.at.sx;
                    a.sy = member.sy * sc.at.sy;
                    a.sz = member.sz * sc.at.sz;
                    out.push_back(std::move(a));
                }
            }
            break;
        }
    }
    return out;
}

std::vector<NodeLayoutData::LayoutDef> NodeLayoutData::layout_defs(int64_t layout, const LayoutContext& context) const {
    std::vector<LayoutDef> out;
    const auto p = props_.find(layout);
    if (p == props_.end()) return out;
    for (const Prop& prop : p->second) {
        const auto m = members_.find(prop.asset_set);
        const auto at = member_at_.find(prop.asset_set);
        if (m == members_.end() || at == member_at_.end() || !set_valid(prop.asset_set, context)) continue;
        for (size_t i = 0; i < m->second.size() && i < at->second.size(); ++i) {
            const auto d = defs_.find(m->second[i]);
            if (d == defs_.end() || !def_valid(d->second, context)) continue;
            LayoutDef item;
            item.prop = prop.idx;
            item.member = static_cast<int>(i);
            item.asset_set = prop.asset_set;
            item.def = m->second[i];
            item.prop_at = prop.at;
            item.member_at = at->second[i];
            out.push_back(item);
        }
    }
    return out;
}

std::vector<repl::NodeLayoutItem> NodeLayoutData::items(const NodeWire& wire, const LayoutRequest& req) const {
    std::vector<repl::NodeLayoutItem> out;
    if (!wire.is_real_node(req.node)) return out;
    const int64_t layout = wire.layout_of(req.node);
    if (layout == 0) return out;
    if (const auto p = props_.find(layout); p != props_.end()) {
        for (const Prop& prop : p->second) {
            if (!set_valid(prop.asset_set, req.context)) continue;
            repl::NodeLayoutItem it = prop.item;
            it.owner_guid = req.node;
            it.owner_secondary = 0;
            it.owner_index = prop.idx;
            out.push_back(std::move(it));
        }
    }
    for (const PlotRow& row : wire.plot_rows_of(req.node, req.context.level)) {
        uint8_t state;
        if (req.plot_states) {
            const auto s = req.plot_states->find(row.plot);
            if (s != req.plot_states->end()) {
                state = s->second;
            } else if (!row.pre_construct) {
                continue;
            } else {
                state = req.plots == PlotPolicy::DataStartingState ? row.starting_state : row.state;
            }
        } else {
            if (!row.pre_construct) continue;   // nobody built on it: it sends nothing
            state = req.plots == PlotPolicy::DataStartingState ? row.starting_state : row.state;
        }
        if (state == 0 || row.building == 0) continue;
        // Service buildings: contributed by MrJambix in #19.
        // the building's asset sets for the state, and an expansion's (world/node_buildings.h: it replaces them or is added)
        const std::vector<int64_t> state_list = state_list_of(row, state);
        for (size_t k = 0; k < state_list.size(); ++k) {
            if (!set_valid(state_list[k], req.context)) continue;
            repl::NodeLayoutItem it;
            it.owner_guid = row.plot;
            it.owner_secondary = state;
            it.owner_index = static_cast<int32_t>(k);
            it.asset_set = state_list[k];   // #19 (MrJambix)
            double qx = row.qx, qy = row.qy, qz = row.qz;
            if (row.qw < 0) {
                qx = -qx;
                qy = -qy;
                qz = -qz;
            }
            it.rotation = repl::Quat{qx, qy, qz};
            it.translation = repl::Vec3d{row.tx, row.ty, row.tz};
            it.scale = repl::Vec3d{row.sx, row.sy, row.sz};
            out.push_back(std::move(it));
        }
    }
    return out;
}

}  // namespace aoc::worldd::world
