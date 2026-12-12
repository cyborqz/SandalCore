// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  spawns/node_populations.cpp (see node_populations.h)
// ============================================================================
#include "spawns/node_populations.h"

#include "npc/area_npcs.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

namespace aoc::worldd::spawns {

namespace {

constexpr const char* kMasterMap = "Verra_World_Master";

std::string reasons_of(const NodePopStats& s) {
    std::vector<std::pair<std::string, size_t>> v;
    for (const auto& [why, n] : s.pop.filtered) v.emplace_back(why_name(why), n);
    if (s.pop.no_template) v.emplace_back("no template", s.pop.no_template);
    if (s.pop.no_asset) v.emplace_back("no asset", s.pop.no_asset);
    if (s.outside) v.emplace_back("outside the area", s.outside);
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    std::string out;
    for (size_t i = 0; i < v.size() && i < 5; ++i) out += (out.empty() ? "" : ", ") + v[i].first + " " + std::to_string(v[i].second);
    return out.empty() ? "nothing" : out;
}

}  // namespace

NodePopulations::NodePopulations(world::ActorRegistry& registry, const world::CityNodes& nodes, const world::NodeWire& wire, const NodePopulationData& data,
                                 std::shared_ptr<const content::PopulationData> population, const TemplateSource& templates, SpawnContext base, const npc::MotionTable* motion,
                                 const AreaConfig& area, Minter mint, uint32_t server_id, Hooks hooks, Config config)
    : registry_(registry), nodes_(nodes), wire_(wire), data_(data), population_(std::move(population)), templates_(templates), base_(std::move(base)), motion_(motion), area_(area),
      mint_(std::move(mint)), server_id_(server_id), hooks_(std::move(hooks)), config_(std::move(config)) {}

const NodePopulations::Entry* NodePopulations::entry_of(int64_t node) const {
    const auto it = entries_.find(node);
    return it == entries_.end() ? nullptr : &it->second;
}
// C.Y.B - C-O-A

std::vector<uint64_t> NodePopulations::actors_of(int64_t node) const {
    std::vector<uint64_t> out;
    const auto it = states_.find(node);
    if (it == states_.end()) return out;
    for (const auto& [ident, l] : it->second.live) {
        if (l.spawn.spawn.camp_prop) continue;   // (a camp prop is no NPC: props_of)
        if (l.actor != 0 && registry_.find(l.actor)) out.push_back(l.actor);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::optional<NodePopulations::Placement> NodePopulations::placement_of(uint64_t actor) const {
    if (actor == 0) return std::nullopt;
    for (const auto& [node, st] : states_) {
        for (const auto& [ident, l] : st.live) {
            if (l.actor == actor) return Placement{node, l.spawn.plot};
        }
    }
    return std::nullopt;
}

std::vector<uint64_t> NodePopulations::props_of(int64_t node) const {
    std::vector<uint64_t> out;
    const auto it = states_.find(node);
    if (it == states_.end()) return out;
    for (const auto& [ident, l] : it->second.live) {
        if (l.spawn.spawn.camp_prop && l.actor != 0 && registry_.find(l.actor)) out.push_back(l.actor);
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool NodePopulations::in_area(const world::CityNodeInfo& info) const {
    return info.map_name == kMasterMap && wire_.is_real_node(info.guid) && wire_.layout_of(info.guid) != 0 && area_.contains(info.x, info.y);
}

NodeSite NodePopulations::site_of(const world::CityNodeInfo& info, int level) const { return node_site_of(nodes_, wire_, info, level); }

SpawnContext NodePopulations::context_of(const world::CityNodeInfo& info, int level) const {
    return node_spawn_context(base_, site_of(info, level), config_.shown_humanoids);
}

bool NodePopulations::same_point(const NodeSpawn& a, const NodeSpawn& b) {
    const DataSpawn& x = a.spawn;
    const DataSpawn& y = b.spawn;
    const auto guid_of = [](const content::NpcAssetRow* r) { return r ? r->guid : 0; };
    const auto inst_of = [](const content::NpcInstanceRow* r) { return r ? r->guid : 0; };
    return guid_of(x.asset) == guid_of(y.asset) && inst_of(x.instance) == inst_of(y.instance) && x.level == y.level && std::fabs(x.x - y.x) < 1.0 && std::fabs(x.y - y.y) < 1.0 &&
           std::fabs(x.z - y.z) < 1.0 && std::fabs(x.yaw - y.yaw) < 0.01;
}

void NodePopulations::remove(uint64_t actor, bool prop) {
    if (actor == 0) return;
    if (registry_.remove(actor)) ++(prop ? props_removed_ : removed_);
    if (!prop && hooks_.despawned) hooks_.despawned(actor);   // (a camp prop is no creature: the fights have nothing to forget)
}

uint64_t NodePopulations::make_prop(Live& l, const world::CityNodeInfo& info) {
    std::string why;
    DataSpawn at = l.spawn.spawn;   // (the point keeps the data's height: it is what the identity compares; the actor stands on the ground)
    if (hooks_.terrain) {
        double ground = 0;
        if (hooks_.terrain(at.x, at.y, &ground) && std::isfinite(ground)) at.z = ground;
    }
    auto w = make_camp_prop_actor(at, mint_, why);
    if (!w) {
        spdlog::warn("[people] {}: a camp prop ({}) was refused: {}", info.display_name, l.spawn.spawn.asset ? l.spawn.spawn.asset->name : std::string("?"), why);
        l.actor = 0;
        return 0;
    }
    const uint64_t id = w->id;
    if (!registry_.add(std::move(*w))) {
        spdlog::warn("[people] {}: a camp prop ({}) was refused by the registry", info.display_name, l.spawn.spawn.asset ? l.spawn.spawn.asset->name : std::string("?"));
        l.actor = 0;
        return 0;
    }
    l.actor = id;
    ++props_made_;
    return id;
}

uint64_t NodePopulations::make(Live& l, double now, const world::CityNodeInfo& info) {
    if (l.spawn.spawn.camp_prop) return make_prop(l, info);   // a goblin camp's tent or totem: a static mesh, no person (spawns/camp_props.h)
    std::string why;
    auto w = make_data_actor(l.spawn.spawn, mint_, server_id_, now, nullptr, why);
    if (!w) {
        spdlog::warn("[people] {}: an NPC ({}) was refused: {}", info.display_name, l.spawn.spawn.asset ? l.spawn.spawn.asset->name : std::string("?"), why);
        l.actor = 0;
        return 0;
    }
    w->npc.spawn_ref = kNodeRefBase + l.slot;
    // a town's people keep the height the data gave them (the layout's, retail's to 1-168 cm): the baked terrain under a city node's bowl lies about 50 m below the town's floor.  A
    // random point of a PopulationArea has no height of its own (ground_by_terrain): the ground under it decides, as in the open world.
    w->npc.ground_by_data = !w->npc.ground_by_terrain;
    // a creature whose data says SnapToGround stands on the ground nearest the height the data gave it even where no floor is within the tight reach of that height: the data draws a town's wolves 4 to
    // 13 m over its street and ten of its animals under it.  A person keeps the data's height (a guard on a tower), and a flyer is only lifted out of the ground.
    if (const content::NpcInstanceRow* inst = l.spawn.spawn.instance; w->npc.ground_by_data && inst && inst->snapping_rule == "SnapToGround" && npc::is_beast_archetype(w->npc.archetype)) {
        w->npc.snaps_to_ground = true;
        w->npc.flies = npc::is_flying_beast_archetype(w->npc.archetype);
    }
    const uint64_t id = w->id;
    if (!registry_.add(std::move(*w))) {
        spdlog::warn("[people] {}: an NPC ({}) was refused by the registry", info.display_name, l.spawn.spawn.asset ? l.spawn.spawn.asset->name : std::string("?"));
        l.actor = 0;
        return 0;
    }
    l.actor = id;
    ++made_;
    if (hooks_.spawned) {
        const content::NpcInstanceRow* inst = l.spawn.spawn.instance;
        const content::NpcRouteRow* route = nullptr;
        if (inst && inst->patrol_route != 0) {
            if (const auto r = population_->routes.find(inst->patrol_route); r != population_->routes.end()) route = &r->second;
        }
        hooks_.spawned(id, inst, route, info, l.spawn.plot);
    }
    return id;
}
// == C Y B | CoA ==

size_t NodePopulations::apply(const world::CityNodeInfo& info, int level, double now, bool first) {
    const NodeSite site = site_of(info, level);
    const SpawnContext ctx = node_spawn_context(base_, site, config_.shown_humanoids);
    const SpawnFilter filter(ctx, motion_);
    NodePopStats stats;
    std::vector<NodeSpawn> props;
    std::vector<NodeSpawn> want = select_node_spawns(*population_, templates_, data_, wire_, site, area_, filter, stats, &props);
    std::map<uint64_t, NodeSpawn> next;
    for (NodeSpawn& w : want) next.emplace(w.ident, std::move(w));
    if (config_.camp_props) {   // the camps' tents, banner and totems stand like people do: by their identity across a level change
        for (NodeSpawn& p : props) next.emplace(p.ident, std::move(p));
    }

    State& st = states_[info.guid];
    size_t removed = 0, kept = 0, added = 0;   // the people's; the camp props' (they stand by the same rule) are counted apart
    size_t props_removed = 0, props_kept = 0, props_added = 0;
    for (auto it = st.live.begin(); it != st.live.end();) {
        const auto n = next.find(it->first);
        const bool prop = it->second.spawn.spawn.camp_prop;
        if (n == next.end() || !same_point(it->second.spawn, n->second)) {
            // the point is gone or stands for another NPC now: its NPC (or corpse) leaves, and a respawn that names it does nothing
            remove(it->second.actor, prop);
            slots_[it->second.slot].open = false;
            it = st.live.erase(it);
            ++(prop ? props_removed : removed);
        } else {
            it->second.spawn = n->second;   // (the same point: refresh the pointers)
            ++(prop ? props_kept : kept);
            ++it;
        }
    }
    for (auto& [ident, w] : next) {
        if (st.live.count(ident)) continue;
        Live l;
        l.spawn = std::move(w);
        l.slot = static_cast<uint32_t>(slots_.size());
        slots_.push_back({info.guid, ident, true});
        make(l, now, info);
        ++(l.spawn.spawn.camp_prop ? props_added : added);
        st.live.emplace(ident, std::move(l));
    }
    Entry& e = entries_[info.guid];
    e.node = info.guid;
    e.level = level;
    e.plots_revision = nodes_.plots_revision(info.guid);   // #19 (MrJambix)
    e.by_source[0] = e.by_source[1] = 0;
    e.desired = 0;
    e.npcs = 0;
    e.stations = 0;
    e.props = 0;
    e.props_desired = 0;
    for (const auto& [ident, l] : st.live) {
        if (l.spawn.spawn.camp_prop) {   // (a camp prop: counted apart, it is no person)
            ++e.props_desired;
            if (l.actor != 0 && registry_.find(l.actor)) ++e.props;
            continue;
        }
        ++e.by_source[l.spawn.source == PopSource::Layout ? 0 : 1];
        ++e.desired;
        if (l.actor == 0) continue;
        const world::WorldActor* made = registry_.find(l.actor);
        if (made && made->kind == world::ActorKind::Station) ++e.stations;
        else ++e.npcs;
    }
    if (e.props_desired != 0 || props_removed != 0) {
        spdlog::info("[people] {}: {} camp props stand ({} stay, {} leave, {} arrive; {} points of the camps' tents, banner and totems)", info.display_name, e.props, props_kept, props_removed, props_added,
                     e.props_desired);
    }
    if (first) {
        spdlog::info("[people] {} ({}, {}): {} NPCs and {} crafting stations ({} from {} layout sets, {} from {} building sets); the rest dropped by {}", info.display_name, node_level_name(level),
                     node_type_name(info.type), e.npcs, e.stations, stats.spawned[0], stats.sets[0], stats.spawned[1], stats.sets[1], reasons_of(stats));
    } else {
        spdlog::info("[people] {} -> {}: {} NPCs and {} crafting stations now ({} stay, {} leave, {} arrive; {} from the layout's {} sets, {} from {} building sets); the rest dropped by {}", info.display_name,
                     node_level_name(level), e.npcs, e.stations, kept, removed, added, stats.spawned[0], stats.sets[0], stats.spawned[1], stats.sets[1], reasons_of(stats));
    }
    return added;
}

size_t NodePopulations::start(double now) {
    if (started_ || !config_.enabled) return 0;
    started_ = true;
    seen_version_ = nodes_.version();
    size_t total = 0;
    size_t nodes = 0;
    for (const world::CityNodeInfo& info : nodes_.nodes()) {
        if (!in_area(info)) continue;
        total += apply(info, nodes_.level_of(info.guid), now, true);
        ++nodes;
    }
    spdlog::info("[people] {} node(s) inside the area, {} NPCs made; they follow the nodes' levels (a level change makes the difference real)", nodes, total);
    return total;
}
// -- C_Y_B x C O A --

size_t NodePopulations::tick(double now) {
    if (!started_) return 0;
    const uint64_t v = nodes_.version();
    if (v == seen_version_) return 0;
    seen_version_ = v;
    size_t rebuilt = 0;
    for (const world::CityNodeInfo& info : nodes_.nodes()) {
        const auto e = entries_.find(info.guid);
        if (e == entries_.end()) continue;
        const int level = nodes_.level_of(info.guid);
        if (level == e->second.level && nodes_.plots_revision(info.guid) == e->second.plots_revision) continue;   // (the node's buildings changed a plot)   // #19 (MrJambix)
        apply(info, level, now, false);
        ++rebuilds_;
        ++rebuilt;
    }
    return rebuilt;
}

uint64_t NodePopulations::respawn(uint32_t ref, double now) {
    if (!is_node_ref(ref)) return 0;
    const size_t idx = ref - kNodeRefBase;
    if (idx >= slots_.size()) return 0;
    Slot& slot = slots_[idx];
    if (!slot.open) return 0;
    const auto st = states_.find(slot.node);
    if (st == states_.end()) return 0;
    const auto it = st->second.live.find(slot.ident);
    if (it == st->second.live.end() || it->second.slot != idx) {
        slot.open = false;
        return 0;
    }
    if (it->second.spawn.spawn.camp_prop) return 0;   // (a camp prop has no reference of its own and nothing dies there: it is made once, with its point)
    const world::CityNodeInfo* info = nodes_.by_guid(slot.node);
    if (!info) return 0;
    const uint64_t id = make(it->second, now, *info);
    if (id != 0) {
        ++respawned_;
        const auto e = entries_.find(slot.node);
        if (e != entries_.end()) e->second.npcs = actors_of(slot.node).size() - std::min(actors_of(slot.node).size(), e->second.stations);
    }
    return id;
}

}  // namespace aoc::worldd::spawns
