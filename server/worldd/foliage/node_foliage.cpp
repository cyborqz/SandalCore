// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  foliage/node_foliage.cpp (see node_foliage.h)
// ============================================================================
#include "foliage/node_foliage.h"

#include "world/node_origins.h"

#include <sqlite3.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

namespace aoc::worldd::foliage {

namespace {

struct Stmt {
    sqlite3_stmt* s = nullptr;
    ~Stmt() {
        if (s) sqlite3_finalize(s);
    }
};

constexpr double kPi = 3.14159265358979323846;

struct Vec {
    double x = 0, y = 0, z = 0;
};

/// A unit quaternion's rotation of a vector.
Vec rotate(double qx, double qy, double qz, double qw, const Vec& v) {
    const double tx = 2.0 * (qy * v.z - qz * v.y), ty = 2.0 * (qz * v.x - qx * v.z), tz = 2.0 * (qx * v.y - qy * v.x);
    return {v.x + qw * tx + (qy * tz - qz * ty), v.y + qw * ty + (qz * tx - qx * tz), v.z + qw * tz + (qx * ty - qy * tx)};
}

const world::node_origins::Origin* captured_origin(int64_t node) {
    for (const world::node_origins::Origin& o : world::node_origins::kOrigins) {
        if (o.node == node) return &o;
    }
    return nullptr;
}

}  // namespace

std::string node_owner_name(int64_t node, int level, int culture) {
    return "IFA_NodeLayoutReplicator_" + std::to_string(node) + "_" + std::to_string(level) + "_" + std::to_string(culture);
}

std::unique_ptr<NodeFoliageData> NodeFoliageData::load(const std::string& path, std::string& error) {
    error.clear();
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
    const auto prepare = [&](Stmt& st, const char* sql, const char* what) {
        if (sqlite3_prepare_v2(db, sql, -1, &st.s, nullptr) == SQLITE_OK) return true;
        error = path + ": " + what + " cannot be read (" + sqlite3_errmsg(db) + "): it was built by a contentc that has no town foliage tables";
        return false;
    };
    const auto text = [](sqlite3_stmt* s, int col) {
        const unsigned char* t = sqlite3_column_text(s, col);
        return t ? std::string(reinterpret_cast<const char*>(t)) : std::string();
    };
    auto out = std::unique_ptr<NodeFoliageData>(new NodeFoliageData());
    std::unordered_map<std::string, uint32_t> type_of;
    {
        Stmt st;
        if (!prepare(st, "SELECT asset_path, component_class, dde_name, dde_id FROM foliage_type_asset ORDER BY asset_path", "the FoliageType assets")) return nullptr;
        while (sqlite3_step(st.s) == SQLITE_ROW) {
            Type t;
            t.path = text(st.s, 0);
            t.component_class = text(st.s, 1);
            t.def_name = text(st.s, 2);
            t.def_id = sqlite3_column_int64(st.s, 3);
            type_of.emplace(t.path, static_cast<uint32_t>(out->types_.size()));
            out->types_.push_back(std::move(t));
        }
    }
    if (out->types_.empty()) {
        error = path + ": foliage_type_asset is empty: this content.db was built without mapc's node_foliage_types.tsv (scripts/extract_game_data.ps1, the foliagetypes step)";
        return nullptr;
    }
    {   // the entries of each definition, then their instances (both in the definitions' own order)
        Stmt st;
        if (!prepare(st, "SELECT def_guid, ord, asset_path, instances FROM node_asset_foliage ORDER BY def_guid, ord", "the definitions' FoliageType entries")) return nullptr;
        while (sqlite3_step(st.s) == SQLITE_ROW) {
            const int64_t def = sqlite3_column_int64(st.s, 0);
            const int ord = sqlite3_column_int(st.s, 1);
            const auto t = type_of.find(text(st.s, 2));
            std::vector<Entry>& list = out->entries_[def];
            if (t == type_of.end() || ord != static_cast<int>(list.size())) {
                error = path + ": node_asset_foliage of definition " + std::to_string(def) + " entry " + std::to_string(ord) + " is out of order or names no FoliageType asset";
                return nullptr;
            }
            Entry e;
            e.type = t->second;
            e.count = static_cast<uint32_t>(std::max(0, sqlite3_column_int(st.s, 3)));
            list.push_back(e);
            ++out->entry_count_;
        }
    }
    {
        Stmt st;
        if (!prepare(st, "SELECT def_guid, ord, idx, tx, ty, tz FROM node_asset_foliage_instance ORDER BY def_guid, ord, idx", "the FoliageType instances")) return nullptr;
        out->points_.reserve(70000);
        int64_t def = 0;
        int ord = -1;
        uint32_t idx = 0;
        while (sqlite3_step(st.s) == SQLITE_ROW) {
            const int64_t d = sqlite3_column_int64(st.s, 0);
            const int o = sqlite3_column_int(st.s, 1);
            if (d != def || o != ord) {
                def = d;
                ord = o;
                idx = 0;
                const auto list = out->entries_.find(d);
                if (list == out->entries_.end() || o < 0 || static_cast<size_t>(o) >= list->second.size() || list->second[static_cast<size_t>(o)].count == 0) {
                    error = path + ": node_asset_foliage_instance names an entry (" + std::to_string(d) + ", " + std::to_string(o) + ") that node_asset_foliage does not have";
                    return nullptr;
                }
                list->second[static_cast<size_t>(o)].first = static_cast<uint32_t>(out->points_.size());
            }
            if (sqlite3_column_int64(st.s, 2) != static_cast<int64_t>(idx)) {
                error = path + ": the instances of definition " + std::to_string(d) + " entry " + std::to_string(o) + " are not numbered 0, 1, 2 ...";
                return nullptr;
            }
            ++idx;
            out->points_.push_back({sqlite3_column_double(st.s, 3), sqlite3_column_double(st.s, 4), sqlite3_column_double(st.s, 5)});
        }
    }
    size_t counted = 0;
    for (const auto& [def, list] : out->entries_) {
        for (const Entry& e : list) counted += e.count;
    }
    if (counted != out->points_.size()) {
        error = path + ": node_asset_foliage counts " + std::to_string(counted) + " instances and node_asset_foliage_instance holds " + std::to_string(out->points_.size());
        return nullptr;
    }
    return out;
}

NodeFoliageData::Layout NodeFoliageData::layout(const world::NodeLayoutData& layouts, int64_t layout_guid, const world::LayoutContext& context, const Place& node) const {
    struct Place_ {
        uint32_t type = 0;
        std::vector<std::array<float, 3>> at;
    };
    std::vector<int> position(types_.size(), -1);
    std::vector<Place_> placed;   // by position
    const double yaw = node.yaw * kPi / 180.0;
    const double cy = std::cos(yaw), sy = std::sin(yaw);
    for (const world::NodeLayoutData::LayoutDef& d : layouts.layout_defs(layout_guid, context)) {
        const auto list = entries_.find(d.def);
        if (list == entries_.end()) continue;
        const world::NodeLayoutData::Xf& m = d.member_at;
        const world::NodeLayoutData::Xf& p = d.prop_at;
        for (const Entry& e : list->second) {
            int& at = position[e.type];
            if (at < 0) {
                at = static_cast<int>(placed.size());
                placed.push_back({e.type, {}});
            }
            std::vector<std::array<float, 3>>& out = placed[static_cast<size_t>(at)].at;
            out.reserve(out.size() + e.count);
            for (uint32_t i = 0; i < e.count; ++i) {
                const std::array<double, 3>& q = points_[e.first + i];
                Vec v{q[0] * m.sx, q[1] * m.sy, q[2] * m.sz};   // the instance in the member's frame, scaled by the member's, turned by its rotation and put at its place
                v = rotate(m.qx, m.qy, m.qz, m.qw, v);
                v = {v.x + m.tx, v.y + m.ty, v.z + m.tz};
                v = {v.x * p.sx, v.y * p.sy, v.z * p.sz};      // ... then the prop's, in the layout's frame
                v = rotate(p.qx, p.qy, p.qz, p.qw, v);
                v = {v.x + p.tx, v.y + p.ty, v.z + p.tz};
                out.push_back({static_cast<float>(node.x + v.x * cy - v.y * sy), static_cast<float>(node.y + v.x * sy + v.y * cy), static_cast<float>(node.z + v.z)});   // ... then the node's
            }
        }
    }
    Layout out;
    out.types = placed.size();
    for (size_t k = 0; k < placed.size(); ++k) {
        if (!types_[placed[k].type].cuttable()) continue;   // its place is taken, and it has no component to name
        Component c;
        c.position = static_cast<int>(k);
        c.type = placed[k].type;
        c.name = k == 0 ? std::string(kCuttableComponentClass) : std::string(kCuttableComponentClass) + "_" + std::to_string(k - 1);
        c.at = std::move(placed[k].at);
        out.components.push_back(std::move(c));
    }
    return out;
}

// ---- following the levels ----------------------------------------------------------------------------------------------------------------------

NodeFoliage::NodeFoliage(Foliage& foliage, const world::CityNodes& nodes, const world::NodeWire& wire, const world::NodeLayoutData& layouts, const NodeFoliageData& data, Config config)
    : foliage_(foliage), nodes_(nodes), wire_(wire), layouts_(layouts), data_(data), config_(config) {}

const NodeFoliage::Entry* NodeFoliage::entry_of(int64_t node) const {
    const auto it = entries_.find(node);
    return it == entries_.end() ? nullptr : &it->second;
}

bool NodeFoliage::show(Entry& e, const world::CityNodeInfo& info, int level) {
    const std::optional<uint16_t> before = e.owner;
    std::optional<uint16_t> now = foliage_.map().node_owner(info.guid, level, config_.culture);
    if (!now) {
        world::LayoutContext ctx;
        ctx.level = level;
        ctx.culture = config_.culture;
        ctx.node_type = info.type;
        ctx.season = config_.season;
        const world::CityZoneInfo* zone = info.zoi_guid != 0 ? nodes_.zone_by_guid(info.zoi_guid) : nullptr;
        ctx.biome = zone ? zone->biome : -1;
        NodeFoliageData::Layout layout = data_.layout(layouts_, wire_.layout_of(info.guid), ctx, {info.x, info.y, info.z, info.yaw});
        if (!layout.components.empty()) {
            FoliageMap::NodeOwner owner;
            owner.name = node_owner_name(info.guid, level, config_.culture);
            owner.node = info.guid;
            owner.level = level;
            owner.culture = config_.culture;
            const world::node_origins::Origin* origin = config_.captured_origins ? captured_origin(info.guid) : nullptr;
            owner.x = origin ? origin->x : info.x;
            owner.y = origin ? origin->y : info.y;
            owner.yaw = origin ? origin->yaw : info.yaw;
            const size_t types = layout.types, instances = layout.instances();
            for (NodeFoliageData::Component& c : layout.components) {
                FoliageMap::NodeComponent nc;
                nc.name = std::move(c.name);
                nc.def_name = data_.types()[c.type].def_name;
                nc.at = std::move(c.at);
                owner.components.push_back(std::move(nc));
            }
            const size_t components = owner.components.size();
            std::string error;
            now = foliage_.add_node_owner(std::move(owner), error);
            if (!now) {
                spdlog::warn("[foliage] {}: the trees of level {} are not added: {}", info.display_name, level, error);
            } else {
                ++made_;
                spdlog::info("[foliage] {} (node {}): level {}: {} cuttable components of {} FoliageTypes, {} instances ({}; the state actor stands at ({:.0f}, {:.0f}, {:.1f}), {:.0f} m to its farthest instance)",
                             info.display_name, info.guid, level, components, types, instances, foliage_.map().owners()[*now].name, foliage_.map().owners()[*now].x, foliage_.map().owners()[*now].y,
                             static_cast<double>(foliage_.map().owners()[*now].z_tenths) / 10.0, foliage_.map().owners()[*now].radius_cm / 100.0);
            }
        }
    }
    if (before && before != now) foliage_.set_owner_active(*before, false);   // the level the town left: its instances are found by no name
    if (now && !foliage_.map().active(*now)) foliage_.set_owner_active(*now, true);
    e.owner = now;
    e.level = level;
    return before != now;
}

size_t NodeFoliage::start() {
    if (started_ || !config_.enabled) return 0;
    started_ = true;
    seen_version_ = nodes_.version();   // before the levels: a change after this is seen by the next tick
    size_t n = 0;
    size_t cuttable = 0;
    for (const int rank : wire_.roster()) {
        const world::CityNodeInfo* info = nodes_.by_rank(rank);
        if (!info || !wire_.is_real_node(info->guid) || wire_.layout_of(info->guid) == 0) continue;
        Entry& e = entries_[info->guid];
        e.node = info->guid;
        e.rank = rank;
        if (show(e, *info, nodes_.level_of_rank(rank))) ++n;
        cuttable += e.owner ? 1 : 0;
    }
    spdlog::info("[foliage] the towns' trees: {} of {} nodes have something to cut at their level ({} owners, {} instances in the towns' layouts in all)", cuttable, entries_.size(), foliage_.map().node_owners(),
                 foliage_.map().node_rows());
    return n;
}

size_t NodeFoliage::tick() {
    if (!started_) return 0;
    const uint64_t version = nodes_.version();
    if (version == seen_version_) return 0;
    seen_version_ = version;
    size_t n = 0;
    for (auto& [node, e] : entries_) {
        const int level = nodes_.level_of_rank(e.rank);
        if (level == e.level) continue;
        const world::CityNodeInfo* info = nodes_.by_rank(e.rank);
        if (!info) continue;
        const int old_level = e.level;
        if (show(e, *info, level)) {
            ++switched_;
            ++n;
        }
        spdlog::info("[foliage] {} (node {}): level {} -> {}: {}", info->display_name, node, old_level, level,
                     e.owner ? "the trees of " + foliage_.map().owners()[*e.owner].name + " are cut now, the old level's are not" : std::string("nothing to cut at this level"));
    }
    return n;
}

}  // namespace aoc::worldd::foliage
