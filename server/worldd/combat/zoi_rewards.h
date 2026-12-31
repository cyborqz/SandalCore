// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/zoi_rewards.h
//
//  The reward tables of the zones of influence (ZOIRecordBase.ZOIRewardTables, exported by contentc version 68 as `zoi_reward`), rolled by a kill inside one.
//  Every ZOI of the design data that names reward tables gives them entries, each a table and an expression that says which creatures roll it (the same forms
//  as a point of interest's entries: "" and "true" always, else DoesNPCContainTag("<tag>") terms joined by ||, a leading ! negating a term).  A kill in the
//  zone rolls an entry's table when it carries the tags the expression asks for; the table's own level gate and the other predicates apply at roll time, as
//  they do for every table (combat/rewards.cpp).  The zone is the kill's own (world/city_nodes.h node_at, world/zoi_surface.h zoi_at).
//
//  Header only: the zone's guid is looked up once per kill, and the few entries it holds are tag-tested; nothing is allocated for a kill outside every zone
//  with tables.
// ============================================================================
#pragma once

#include "combat/poi_rewards.h"
#include "content/content_db.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace aoc::worldd::combat {

/// The reward tables of the zones of influence, parsed and ready for the kills.
class ZoiRewards {
public:
    struct Entry {
        int          ord = 0;
        PoiInclusion inclusion;
        int64_t      table = 0;
    };
    struct Zoi {
        int64_t            zoi_guid = 0;
        std::string        name;
        std::vector<Entry> entries;
    };
    struct LoadReport {
        size_t                   zois = 0;       // zones of influence kept (with at least one parsed entry)
        size_t                   entries = 0;    // entries parsed
        std::vector<std::string> rejected;       // one line for each entry that was rejected, for the log
    };

    /// Replaces what is held with `rows`.  An entry whose expression does not parse is left out and named in the report.
    LoadReport load(const std::vector<content::ZoiRewardRow>& rows) {
        LoadReport report;
        zois_.clear();
        by_guid_.clear();
        for (const content::ZoiRewardRow& row : rows) {
            if (row.zoi_guid == 0) continue;   // a row with no zone names no zone of influence
            auto found = by_guid_.find(row.zoi_guid);
            if (found == by_guid_.end()) {
                Zoi z;
                z.zoi_guid = row.zoi_guid;
                z.name = row.zoi_name;
                zois_.push_back(std::move(z));
                found = by_guid_.emplace(row.zoi_guid, zois_.size() - 1).first;
            }
            Zoi& z = zois_[found->second];
            for (const content::ZoiRewardEntry& r : row.entries) {
                std::optional<PoiInclusion> inclusion = parse_poi_inclusion(r.inclusion);
                if (!inclusion) {
                    report.rejected.push_back(row.zoi_name + " (" + std::to_string(row.zoi_guid) + ") entry " + std::to_string(r.ord) + " (reward table " + std::to_string(r.reward_table) +
                                              "): the expression \"" + r.inclusion +
                                              "\" is not empty, true or DoesNPCContainTag(\"<tag>\") terms joined by || (a leading ! negates a term)");
                    continue;
                }
                z.entries.push_back({r.ord, std::move(*inclusion), r.reward_table});
                ++report.entries;
            }
        }
        // each zone's entries are in ord order with a duplicate ord kept once (the first row's); a zone with no entry is left out
        std::vector<Zoi> kept;
        by_guid_.clear();
        for (Zoi& z : zois_) {
            std::stable_sort(z.entries.begin(), z.entries.end(), [](const Entry& a, const Entry& b) { return a.ord < b.ord; });
            std::vector<Entry> unique;
            unique.reserve(z.entries.size());
            for (Entry& e : z.entries) {
                if (!unique.empty() && unique.back().ord == e.ord) {
                    if (report.entries > 0) --report.entries;
                    continue;
                }
                unique.push_back(std::move(e));
            }
            if (unique.empty()) continue;
            z.entries = std::move(unique);
            by_guid_[z.zoi_guid] = kept.size();
            kept.push_back(std::move(z));
            ++report.zois;
        }
        zois_ = std::move(kept);
        return report;
    }

    bool empty() const { return zois_.empty(); }
    const std::vector<Zoi>& zois() const { return zois_; }
    const Zoi* find(int64_t zoi_guid) const {
        const auto it = by_guid_.find(zoi_guid);
        return it == by_guid_.end() ? nullptr : &zois_[it->second];
    }
    bool has_zoi(int64_t zoi_guid) const { return by_guid_.find(zoi_guid) != by_guid_.end(); }

    /// Every reward table the entries name (the reward book must hold them).
    std::set<int64_t> tables() const {
        std::set<int64_t> out;
        for (const Zoi& z : zois_) {
            for (const Entry& e : z.entries) out.insert(e.table);
        }
        return out;
    }

    /// Appends the table of each of the zone's entries whose expression holds for `npc_tags` to `roots` (`zoi_name_out`: the zone's name; `added_tables_out`: the
    /// tables appended).  The number of tables added; 0 for a zone that is none or whose entries all fail their expression.
    size_t add_tables(int64_t zoi_guid, const std::vector<std::string>& npc_tags, std::vector<int64_t>& roots, std::string* zoi_name_out = nullptr,
                      std::vector<int64_t>* added_tables_out = nullptr) const {
        if (zoi_name_out) zoi_name_out->clear();
        if (added_tables_out) added_tables_out->clear();
        const Zoi* z = find(zoi_guid);
        if (!z) return 0;
        if (zoi_name_out) *zoi_name_out = z->name;
        size_t added = 0;
        for (const Entry& e : z->entries) {
            if (!e.inclusion.holds(npc_tags)) continue;
            roots.push_back(e.table);
            if (added_tables_out) added_tables_out->push_back(e.table);
            ++added;
        }
        return added;
    }

private:
    std::vector<Zoi>                 zois_;
    std::map<int64_t, size_t>        by_guid_;
};

}  // namespace aoc::worldd::combat
