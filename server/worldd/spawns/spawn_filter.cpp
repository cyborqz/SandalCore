// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  spawns/spawn_filter.cpp  (see spawn_filter.h)
// ============================================================================
#include "spawns/spawn_filter.h"

#include "spawns/camp_props.h"

#include <algorithm>
#include <cmath>

namespace aoc::worldd::spawns {

const char* why_name(Why w) {
    switch (w) {
        case Why::Spawns: return "spawns";
        case Why::DevOnly: return "dev only";
        case Why::NotWorldMap: return "not the world map's";
        case Why::Blacklisted: return "blacklisted";
        case Why::Gated: return "spawned by a quest, event, phase or building";
        case Why::NodeLevel: return "node level";
        case Why::Culture: return "culture";
        case Why::NodeOrZone: return "node or zone of influence";
        case Why::NodeType: return "node type";
        case Why::Biome: return "biome";
        case Why::Season: return "season";
        case Why::Weather: return "weather";
        case Why::TimeOfDay: return "time of day";
        case Why::RequiredTag: return "required gameplay tag";
        case Why::Prop: return "a prop";
        case Why::Hidden: return "hidden";
        case Why::Placeholder: return "placeholder material";
        case Why::NoMesh: return "no mesh";
        case Why::NoAnimation: return "no animation (T-pose)";
        case Why::Appearance: return "needs an NPCAppearance";
    }
    return "?";
}

const char* why_text(Why w) {
    switch (w) {
        case Why::Spawns: return "spawns";
        case Why::DevOnly: return "a record on its way is bDevOnly";
        case Why::NotWorldMap: return "its WorldSpawn is not the world map's: a quest, event or phase spawn, a node's layout or a test map";
        case Why::Blacklisted: return "its set or instance is blacklisted";
        case Why::Gated: return "a quest objective, an event, a story arc phase, a building level, a layout or an action response spawns its set when its turn comes";
        case Why::NodeLevel: return "its PopulationFilter wants another node level than this world's";
        case Why::Culture: return "its PopulationFilter wants another culture";
        case Why::NodeOrZone: return "its PopulationFilter names a node, or a zone of influence the point is not in";
        case Why::NodeType: return "its PopulationFilter wants another node type";
        case Why::Biome: return "its PopulationFilter wants another biome";
        case Why::Season: return "its PopulationFilter wants another season";
        case Why::Weather: return "its PopulationFilter wants another weather";
        case Why::TimeOfDay: return "its PopulationFilter wants another hour of the game day";
        case Why::RequiredTag: return "its PopulationFilter requires a gameplay tag the spawner does not carry";
        case Why::Prop: return "the asset is tagged npc.type.prop";
        case Why::Hidden: return "the Blueprint's actor or mesh is hidden: a controller, a gate, a cloud";
        case Why::Placeholder: return "the Blueprint's mesh wears the engine's pink placeholder material";
        case Why::NoMesh: return "the Blueprint has no mesh";
        case Why::NoAnimation: return "the Blueprint's mesh has no AnimClass: it would stand in a T-pose";
        case Why::Appearance: return "a humanoid whose body is merged from an NPCAppearanceComponent that a generic open does not carry: it would be invisible";
    }
    return "?";
}
// (C-O-A + C Y B)

std::string archetype_leaf(const std::string& archetype_path) {
    const size_t dot = archetype_path.rfind('.');
    std::string leaf = archetype_path.substr(dot == std::string::npos ? 0 : dot + 1);
    if (leaf.rfind("Default__", 0) == 0) leaf = leaf.substr(9);
    if (leaf.size() > 2 && leaf.compare(leaf.size() - 2, 2, "_C") == 0) leaf.resize(leaf.size() - 2);
    return leaf;
}

int SpawnFilter::node_level_number(const std::string& name) {
    static const char* const kLevels[] = {"Wilderness", "Crossroads", "Encampment", "Village", "Town", "City", "Metropolis", "cCount"};
    for (int i = 0; i < 8; ++i) {
        if (name == kLevels[i]) return i;
    }
    return -1;
}

namespace {

bool has(const std::vector<std::string>& list, const std::string& v) { return std::find(list.begin(), list.end(), v) != list.end(); }

bool has_time_window(const content::PopFilter& f) {
    return f.time_of_day_start >= 0.0 && f.time_of_day_start < 24.0 &&
           f.time_of_day_end >= 0.0 && f.time_of_day_end < 24.0;
}

}  // namespace

int SpawnFilter::hour_of(double game_hour) {
    if (!std::isfinite(game_hour)) return 0;
    // (a clock that was just set to hour 20 may read 19.9999999: the windows' edges are whole hours, so a hair under one is on it)
    const double wrapped = std::fmod(game_hour, 24.0);
    const int h = static_cast<int>(std::floor(wrapped + 1e-6));
    return ((h % 24) + 24) % 24;
}

bool SpawnFilter::ignores_hour_window(const content::NpcWorldSpawn* world_spawn) {
    // Citadel of Steelbloom keeps its daytime Forsaken Blades garrison constant all day without day/night shift swaps.
    return world_spawn != nullptr && world_spawn->name == "RVR_CSB_Base_Pop";
}

Why SpawnFilter::point(const content::PopulationData& data, const content::NpcWorldSpawn* world_spawn, const content::NpcSetRow& set, const content::NpcInstanceRow& instance) const {
    if ((world_spawn && world_spawn->dev_only) || set.dev_only || instance.dev_only) return Why::DevOnly;
    if (!ctx_.enabled) {
        // the filter off keeps stage 2's behaviour: the blacklists and nothing else
        return (set.blacklisted || instance.blacklisted) ? Why::Blacklisted : Why::Spawns;
    }
    if (world_spawn && world_spawn->map_name != ctx_.map_name) return Why::NotWorldMap;
    if (set.blacklisted || instance.blacklisted) return Why::Blacklisted;
    if (const auto g = data.gates.find(set.guid); g != data.gates.end()) {
        for (const std::string& source : g->second) {
            if (ctx_.active_gates.count(source) == 0) return Why::Gated;
        }
    }
    return Why::Spawns;
}

Why SpawnFilter::filter(const content::PopFilter& f, const std::set<std::string>& tags, int64_t zoi) const {
    return filter_at_hour(f, tags, zoi, ctx_.hour);
}

Why SpawnFilter::filter_at_hour(const content::PopFilter& f, const std::set<std::string>& tags, int64_t zoi, double hour) const {
    const int level = node_level_number(ctx_.node_level);
    const int lo = node_level_number(f.node_level_min), hi = node_level_number(f.node_level_max);
    // cCount (7) is no level: a filter that bounds the level with it is the design data's "never" (StartArcSpawn and the like)
    if (lo < 0 || hi < 0 || lo >= 7 || hi >= 7 || level < lo || level > hi) return Why::NodeLevel;
    if (!f.cultures.empty() && !has(f.cultures, ctx_.culture)) return Why::Culture;
    if (!f.node_ids.empty() && std::find(f.node_ids.begin(), f.node_ids.end(), ctx_.node_id) == f.node_ids.end()) return Why::NodeOrZone;
    // a zone of influence: the point's own (G1: the Riverlands' grid); an area with none (E1's circle: zoi 0) matches no zone
    // (Nodes 1, stage 3b: the context's own zone stands in for a point that has none, a node's populations)
    const int64_t zone = zoi != 0 ? zoi : ctx_.zone;
    if (!f.zones.empty() && (zone == 0 || std::find(f.zones.begin(), f.zones.end(), zone) == f.zones.end())) return Why::NodeOrZone;
    if (!f.node_types.empty() && !has(f.node_types, ctx_.node_type)) return Why::NodeType;
    if (!f.biomes.empty() && !has(f.biomes, ctx_.biome)) return Why::Biome;
    if (!f.seasons.empty() && !has(f.seasons, ctx_.season)) return Why::Season;
    if (!f.weather.empty() && !has(f.weather, ctx_.weather)) return Why::Weather;
    if (has_time_window(f)) {
        // both endpoints are inclusive on whole hours: 5 to 20 and 20 to 5 overlap at hours 5 and 20, and 18 to 21 holds through hour 21 and leaves at hour 22
        const int a = static_cast<int>(std::floor(f.time_of_day_start));
        const int b = static_cast<int>(std::floor(f.time_of_day_end));
        const int h = hour_of(hour);
        const bool in = a <= b ? (h >= a && h <= b) : (h >= a || h <= b);
        if (!in) return Why::TimeOfDay;
    }
    // the siege states are mutually exclusive: the ones a filter requires are any-of (a node carries SiegeInactive); every other required tag is all-of
    constexpr const char* kSiegeStates = "War.Siege.States.";
    bool siege_required = false, siege_carried = false;
    for (const std::string& t : f.required_tags) {
        const bool carried = tags.count(t) != 0 || ctx_.world_tags.count(t) != 0;
        if (t.rfind(kSiegeStates, 0) == 0) {
            siege_required = true;
            siege_carried = siege_carried || carried;
        } else if (!carried) {
            return Why::RequiredTag;
        }
    }
    if (siege_required && !siege_carried) return Why::RequiredTag;
    return Why::Spawns;
}

Why SpawnFilter::visuals(const content::NpcAssetRow& asset) const {
    if (!motion_ || asset.archetype_path.empty()) return Why::Spawns;
    const auto m = motion_->find(asset.archetype_path);
    if (!m || !m->has_visuals_columns) return Why::Spawns;   // not a pawn: the generic template's verdict says so; an old table says nothing
    if (m->hidden) return Why::Hidden;
    if (m->placeholder) return Why::Placeholder;
    if (m->mesh.empty()) return Why::NoMesh;
    if (m->anim.empty()) return Why::NoAnimation;
    if (m->appearance_dependent() && !ctx_.humanoids && ctx_.shown_humanoids.count(archetype_leaf(asset.archetype_path)) == 0 && !(ctx_.looks_ok && ctx_.looks_ok(asset))) return Why::Appearance;
    return Why::Spawns;
}

std::set<std::string> SpawnFilter::spawn_tags(const content::PopulationData& data, const content::NpcSetRow& set, const content::NpcInstanceRow& instance, int64_t asset_set,
                                              const content::NpcAssetRow& asset) {
    std::set<std::string> tags(instance.tags.begin(), instance.tags.end());
    tags.insert(set.tags.begin(), set.tags.end());
    tags.insert(asset.tags.begin(), asset.tags.end());
    if (const auto it = data.asset_set_tags.find(asset_set); it != data.asset_set_tags.end()) tags.insert(it->second.begin(), it->second.end());
    return tags;
}

Why SpawnFilter::asset(const content::PopulationData& data, const content::NpcWorldSpawn* world_spawn, const content::NpcSetRow& set, const content::NpcInstanceRow& instance,
                       int64_t asset_set, const content::NpcAssetRow& asset, int64_t zoi) const {
    if (asset.dev_only) return Why::DevOnly;
    if (!ctx_.enabled) return Why::Spawns;
    // the filter that counts: the most specific override, else the asset's own
    const content::PopFilter* f = &effective_filter(data, world_spawn, set, instance, asset);
    const std::set<std::string> tags = spawn_tags(data, set, instance, asset_set, asset);
    // Citadel of Steelbloom keeps its daytime garrison constant all day: judge its filter at hour 12 regardless of ctx_.hour
    const Why w = ignores_hour_window(world_spawn) ? filter_at_hour(*f, tags, zoi, 12.0) : filter(*f, tags, zoi);
    if (w != Why::Spawns) return w;
    if (keeps_camp_prop(asset, set)) return Why::Spawns;   // a goblin camp's tent, banner or totem of a node or an open-world camp that shows them: a mesh, no pawn (spawns/camp_props.h)
    if (std::find(asset.tags.begin(), asset.tags.end(), "npc.type.prop") != asset.tags.end()) return Why::Prop;
    return visuals(asset);
}

bool SpawnFilter::keeps_camp_prop(const content::NpcAssetRow& asset, const content::NpcSetRow& set) const {
    if (!is_camp_prop_asset(asset)) return false;
    return ctx_.camp_props || (ctx_.enabled && ctx_.open_camp_props && camp_props_in_set(set.name));
}

const content::PopFilter& SpawnFilter::effective_filter(const content::PopulationData& data, const content::NpcWorldSpawn* world_spawn, const content::NpcSetRow& set,
                                                        const content::NpcInstanceRow& instance, const content::NpcAssetRow& asset) {
    int64_t override_guid = instance.filter_override;
    if (override_guid == 0) override_guid = set.filter_override;
    if (override_guid == 0 && world_spawn) override_guid = world_spawn->filter_override;
    if (override_guid != 0) {
        if (const auto it = data.filters.find(override_guid); it != data.filters.end()) return it->second;
    }
    return asset.filter;
}

bool SpawnFilter::depends_on_hour(const content::PopulationData& data, const content::NpcWorldSpawn* world_spawn, const content::NpcSetRow& set, const content::NpcInstanceRow& instance,
                                  int64_t zoi) const {
    if (!ctx_.enabled || ignores_hour_window(world_spawn) || point(data, world_spawn, set, instance) != Why::Spawns) return false;
    for (const int64_t set_guid : instance.asset_sets) {
        const auto as = data.asset_sets.find(set_guid);
        if (as == data.asset_sets.end()) continue;
        for (const auto& [asset_guid, weight] : as->second) {
            const auto a = data.assets.find(asset_guid);
            if (a == data.assets.end() || a->second.archetype_path.empty()) continue;
            const content::PopFilter& f = effective_filter(data, world_spawn, set, instance, a->second);
            if (!has_time_window(f)) continue;
            const int start = static_cast<int>(std::floor(f.time_of_day_start));
            const int end = static_cast<int>(std::floor(f.time_of_day_end));
            if (((end - start + 24) % 24) == 23) continue;   // inclusive window covers all 24 whole hours
            // the asset at the first whole hour its window holds
            SpawnContext at_open = ctx_;
            at_open.hour = static_cast<double>(start);
            if (SpawnFilter(std::move(at_open), motion_).asset(data, world_spawn, set, instance, set_guid, a->second, zoi) == Why::Spawns) return true;
        }
    }
    return false;
}

}  // namespace aoc::worldd::spawns
