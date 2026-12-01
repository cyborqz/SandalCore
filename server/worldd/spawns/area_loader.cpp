// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  spawns/area_loader.cpp
//
//  See area_loader.h.
// ============================================================================
#include "spawns/area_loader.h"
#include "respawn/make_shrines.h"
#include "spawns/generic_npc.h"

#include "market/market.h"
#include "spawns/npc_looks.h"
#include "world/interaction_state.h"

#include <spdlog/spdlog.h>

#include <cmath>
#include <sstream>

namespace aoc::worldd::spawns {

namespace {

std::string leaf_of(const std::string& archetype_path) {
    const size_t dot = archetype_path.rfind('.');
    std::string leaf = archetype_path.substr(dot == std::string::npos ? 0 : dot + 1);
    if (leaf.rfind("Default__", 0) == 0) leaf = leaf.substr(9);
    if (leaf.size() > 2 && leaf.compare(leaf.size() - 2, 2, "_C") == 0) leaf.resize(leaf.size() - 2);
    return leaf;
}

uint64_t mix(uint64_t z) {
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

/// The warehouse mailbox's quest object: the component and interaction the data names, for the instances that share no actor definition.
constexpr int64_t kMailboxComponent = 6064634013971120329ll;
constexpr int64_t kMailboxInteraction = 6064631686289752065ll;

}  // namespace

std::string AreaReport::describe() const {
    std::ostringstream o;
    if (area.region) {
        o << "area: the Riverlands (" << region::kRiverlandsRectCount << " rectangles, " << region::kRiverlandsAreaCells * (region::kCellCm / 100.0) * (region::kCellCm / 100.0) / 1.0e6
          << " km2, " << region::kZoiCount << " zones of influence)";
    } else {
        o << "area: centre (" << static_cast<long long>(area.center_x) << ", " << static_cast<long long>(area.center_y) << ") cm, radius " << area.radius_cm / 100.0 << " m";
    }
    o << ": " << data_npcs << " NPCs from the data (" << population.points_in_area << " placement points and " << population.area_points << " random points of "
      << population.area_sets << " area sets in the area: " << population.generic_spawned << " NPCs made from a generic Blueprint template, " << population.area_spawned
      << " from area points, " << population.no_template << " points without any template, " << population.blacklisted << " blacklisted, " << population.no_asset
      << " without an asset, " << population.filtered_total() << " dropped by the spawn filter), " << captured_npcs << " captured NPCs (" << duplicates << " dropped as the data's), " << gatherables << " resource nodes, " << gm_vendors
      << " GM vendors, " << shrines_made << " Embersprings (" << respawn_points.size() << " respawn points in the area, " << shrines_no_record << " without a respawn definition, " << shrines_refused << " refused)";
    return o.str();
}
// (Cyb) (C.O.A)

std::optional<world::WorldActor> make_data_actor(const DataSpawn& s, const Minter& mint, uint32_t server_id, double world_time, InstanceParams* params, std::string& error,
                                                 const content::ObjectData* objects) {
    InstanceParams p;
    p.x = s.x;
    p.y = s.y;
    p.z = s.z;
    p.yaw_degrees = s.yaw;
    p.level = s.level;
    p.server_id = server_id;
    p.world_time = world_time;
    p.pop_instance = s.instance ? s.instance->guid : 0;
    p.pop_asset = s.asset ? s.asset->guid : 0;
    p.seed = s.seed;
    if (s.open && s.open->category == "prop" && s.instance) {   // a quest object: the definitions its interactable and its actor are made from
        p.component_def = s.instance->interact_component != 0 ? s.instance->interact_component : (s.asset ? s.asset->interact_component : 0);
        p.interact_def = s.instance->interact_response != 0 ? s.instance->interact_response : (s.asset ? s.asset->interaction_def : 0);
        if (objects) {
            if (const auto it = objects->instance_iad.find(s.instance->guid); it != objects->instance_iad.end()) p.actor_def = it->second;
            // the interaction of the definition's first input is what the component lists (the instance's own response is 0 on a crate or a site)
            if (const auto it = objects->interactables.find(p.component_def); it != objects->interactables.end() && it->second.pid != 0) p.interact_def = it->second.pid;
        }
        // a commission board's instance may name one of its two definitions or neither (6 of the 29): the board's own stand in
        if (s.asset && is_board_path(s.asset->archetype_path)) {
            if (p.component_def == 0) p.component_def = kBoardComponent;
            if (p.interact_def == 0) p.interact_def = kBoardInteraction;
        }
        // the shared mailbox instances name no definitions: the warehouse mailbox's own quest object stands in, with or without the object data
        if (s.asset && is_mailbox_path(s.asset->archetype_path)) {
            if (p.component_def == 0) p.component_def = kMailboxComponent;
            if (p.interact_def == 0) p.interact_def = kMailboxInteraction;
        }
    }
    if (params) *params = p;
    std::optional<OpenTemplate> manager;
    const OpenTemplate* open = s.open;
    if (open && s.instance && market::is_manager_instance(s.instance->guid, s.instance->interact_response)) {
        manager = market::manager_open(*open, s.instance->interact_component, s.instance->interact_response);
        if (!manager) {
            error = "the Marketplace Manager's open has no interactable component";
            return std::nullopt;
        }
        open = &*manager;
    }
    auto w = instantiate(*open, mint, p, error);
    if (!w) return std::nullopt;
    if (s.instance) w->npc.interactable_def = s.instance->interact_component != 0 ? s.instance->interact_component : (s.asset ? s.asset->interact_component : 0);   // (what an Interact objective names)
    // the mailbox's class reads the plain actor's properties and the four guid words, not the state-machine actor's own properties the quest object's branch writes
    if (s.open && is_mailbox_path(s.open->archetype_path)) keep_mailbox_actor_properties(w->actor.obj);
    if (s.looks) {   // a humanoid is dressed and named by the data, not by the recording its open came from (a failure leaves the recorded look: the NPC still stands)
        std::string look_error;
        if (!s.looks->dress(*w, s, look_error)) spdlog::debug("[looks] {}: {}", s.asset ? s.asset->name : std::string("?"), look_error);
    }
    // its pose: the instance's idle animation, as the game's server sets it (a recorded open's own pose is the recording's)
    if (std::string idle_error; !apply_idle_animation(*w, s.instance, idle_error)) spdlog::debug("[looks] {}: {}", s.asset ? s.asset->name : std::string("?"), idle_error);
    w->npc.source = world::Source::Data;
    w->npc.ground_by_terrain = s.from_area;
    w->npc.asset_guid = p.pop_asset;
    w->npc.instance_guid = p.pop_instance;
    w->npc.vendor_guid = s.instance ? s.instance->vendor : 0;
    // its conversation: the instance's own root, else its asset's
    w->npc.dialogue_root = (s.instance && s.instance->dialogue_root != 0) ? s.instance->dialogue_root : (s.asset ? s.asset->dialogue_root : 0);
    w->npc.home_x = s.x;
    w->npc.home_y = s.y;
    w->npc.home_z = s.z;
    // how far it notices and follows: the instance's own radius when it overrides the asset's [R: research/combat 6]
    // [R: the data, retest 3] an override with a radius of 0 on a Timid asset (Rabid_Timid, Deer_Timid, Spider_Timid, Raven_Timid: 31 of 31 instances of Pop_TimidGrem) is "never
    // notices a player"; the same override on the camps' wolves, goblins and bandits keeps the Blueprint's default, because they attack on sight [user, retest 3]; no override with no
    // radius is "the Blueprint's", the AI's default
    if (s.instance && s.instance->override_aggro) {
        if (s.instance->aggro_radius > 0) w->npc.aggro_radius_cm = s.instance->aggro_radius;
        else if (s.asset && s.asset->asset_ref.find("_Timid.") != std::string::npos) w->npc.aggro_off = true;
    } else if (s.asset && s.asset->aggro_radius > 0) {
        w->npc.aggro_radius_cm = s.asset->aggro_radius;
    }
    if (s.asset && s.asset->leash_radius > 0) w->npc.leash_radius_cm = s.asset->leash_radius;
    if (s.instance) {
        w->npc.respawn_seconds = s.instance->respawn_time;
        w->npc.respawn_variance = s.instance->respawn_variance;
    }
    // what its death does: the tables its asset and instance name, how it comes back
    w->npc.spawn_tags = s.tags;
    if (s.asset) w->npc.loot_tables.insert(w->npc.loot_tables.end(), s.asset->loot_tables.begin(), s.asset->loot_tables.end());
    if (s.instance) {
        w->npc.loot_tables.insert(w->npc.loot_tables.end(), s.instance->loot_tables.begin(), s.instance->loot_tables.end());
        w->npc.respawn_rule = s.instance->respawn_rule;
    }
    return w;
}

std::optional<AreaReport> load_area(world::ActorRegistry& registry, const AreaSources& sources, const AreaConfig& area, const Minter& mint, uint32_t server_id,
                                    double world_time, std::string& error) {
    if (!sources.db || !sources.captured) {
        error = "the area needs content.db and the captured spawns";
        return std::nullopt;
    }
    AreaReport report;
    report.area = area;
    auto loaded = sources.db->population_data(error);
    if (!loaded) return std::nullopt;
    // (kept by the report: the node populations select from the same chain, and an NPC's life needs its instance's and route's rows)
    report.data = std::make_shared<const content::PopulationData>(std::move(*loaded));
    const content::PopulationData* population = report.data.get();

    report.respawn_points = respawn_points(*population, area);
    const TemplateSource templates{sources.captured, sources.generic, sources.looks};
    const std::vector<DataSpawn> data = select_data_spawns(*population, templates, area, report.population, sources.filter);
    const auto note = [&](std::string n) {
        if (report.notes.size() < 20) report.notes.push_back(std::move(n));
    };

    // the data's NPCs
    struct Placed { double x, y; std::string archetype; };
    std::vector<Placed> placed;
    for (const DataSpawn& s : data) {
        InstanceParams p;
        std::string why;
        auto w = make_data_actor(s, mint, server_id, world_time, &p, why, sources.objects);
        if (!w) {
            ++report.refused;
            note("a data NPC (" + leaf_of(s.open->archetype_path) + ") was refused: " + why);
            continue;
        }
        if (s.instance) {
            report.instances.emplace(s.instance->guid, *s.instance);
            if (s.instance->patrol_route != 0) {
                if (const auto r = population->routes.find(s.instance->patrol_route); r != population->routes.end()) report.routes.emplace(r->first, r->second);
            }
            report.recipes.push_back({s.open, p, w->npc, s});
            w->npc.spawn_ref = static_cast<uint32_t>(report.recipes.size());
            report.recipes.back().info.spawn_ref = w->npc.spawn_ref;
        }
        const std::string path = s.open->archetype_path;
        const double x = w->x, y = w->y;
        const bool prop = w->kind == world::ActorKind::Prop;
        if (prop) {   // a quest object: the world remakes it after its use
            PropRecipe recipe;
            recipe.open = s.open;
            recipe.params = p;
            recipe.instance = s.instance ? s.instance->guid : 0;
            recipe.respawn = s.instance ? s.instance->respawn_time : 0;
            recipe.variance = s.instance ? s.instance->respawn_variance : 0;
            recipe.actor = w->id;
            report.props.push_back(recipe);
            w->prop.slot = static_cast<uint32_t>(report.props.size());
        }
        if (!registry.add(std::move(*w))) {
            ++report.refused;
            note("a data NPC could not be added to the registry");
            if (prop) report.props.pop_back();
            continue;
        }
        if (prop) continue;   // (a quest object is no NPC: the NPC counts and the duplicate check leave it out)
        placed.push_back({x, y, path});
        ++report.data_npcs;
        ++report.npcs_by_archetype[leaf_of(path)];
    }
// C_Y_B and CoA

    // the captured ones: an NPC is dropped when the data has one of its archetype at the same point
    std::vector<Placed> nodes;
    for (size_t i = 0; i < sources.captured->spawns().size(); ++i) {
        const CapturedSpawn& c = sources.captured->spawns()[i];
        if (!area.contains(c.x, c.y)) continue;
        const bool npc = c.open->category == "npc";
        const std::vector<Placed>& against = npc ? placed : nodes;
        const double near = npc ? kSamePointCm : 50.0;
        bool dup = false;
        for (const Placed& p : against) {
            if (p.archetype == c.open->archetype_path && std::hypot(p.x - c.x, p.y - c.y) <= near) {
                dup = true;
                break;
            }
        }
        if (dup) {
            ++(npc ? report.duplicates : report.gatherable_duplicates);
            continue;
        }
        InstanceParams p;
        p.keep_captured_position = true;
        p.server_id = server_id;
        p.world_time = world_time;
        p.seed = mix(0xC0FFEEull ^ static_cast<uint64_t>(i));
        std::string why;
        auto w = instantiate(*c.open, mint, p, why);
        if (!w) {
            ++report.refused;
            note("a captured spawn (" + leaf_of(c.open->archetype_path) + ") was refused: " + why);
            continue;
        }
        // the spawn stands where its capture saw it: the registry's position is the capture's own place for this spawn
        w->x = c.x;
        w->y = c.y;
        w->z = c.z;
        w->npc.source = world::Source::Captured;
        w->npc.home_x = c.x;
        w->npc.home_y = c.y;
        w->npc.home_z = c.z;
        const std::string path = c.open->archetype_path;
        if (!registry.add(std::move(*w))) {
            ++report.refused;
            note("a captured spawn could not be added to the registry");
            continue;
        }
        if (npc) {
            placed.push_back({c.x, c.y, path});
            ++report.captured_npcs;
            ++report.npcs_by_archetype[leaf_of(path)];
        } else {
            nodes.push_back({c.x, c.y, path});
            ++report.gatherables;
        }
    }

    // the GM vendors
    if (sources.gm) {
        const OpenTemplate* tpl = sources.captured->template_for(kGmVendorArchetype);
        if (!tpl) {
            note(std::string("the vendor archetype ") + kGmVendorArchetype + " has no capture: no GM vendors");
        } else {
            const auto& defs = sources.gm->vendors();
            const std::vector<vendor::GmPlacement> layout = vendor::gm_layout(defs.size(), area, kLoginSpotYaw, kLoginSpotZ);
            for (size_t i = 0; i < defs.size(); ++i) {
                InstanceParams p;
                p.x = layout[i].x;
                p.y = layout[i].y;
                p.z = layout[i].z;
                p.yaw_degrees = layout[i].yaw_degrees;
                p.server_id = server_id;
                p.world_time = world_time;
                p.name = defs[i].label;
                p.clear_population = true;   // the records of the retail "Siege Vendor" would put its name over this one on the client

                p.seed = mix(0x6D5E11ull ^ static_cast<uint64_t>(defs[i].guid));
                std::string why;
                auto w = instantiate(*tpl, mint, p, why);
                if (!w) {
                    ++report.refused;
                    note("the GM vendor " + defs[i].label + " was refused: " + why);
                    continue;
                }
                // the client offers an interaction only for an input the server allows (UInteractableComponent::CanInputActivate, replicated, in no
                // captured NPC open): the four inputs are allowed.  The per-player part of the gate, the player's guid in the two state maps, is the
                // actor view's (world/interaction_state.h)
                if (!world::allow_inputs(w->actor)) {
                    ++report.refused;
                    note("the GM vendor " + defs[i].label + " has no interactable component to allow inputs on");
                    continue;
                }
                w->npc.source = world::Source::Runtime;
                w->npc.name = defs[i].label;
                w->npc.vendor_guid = defs[i].guid;
                w->npc.is_gm_vendor = true;
                w->npc.home_x = layout[i].x;
                w->npc.home_y = layout[i].y;
                w->npc.home_z = layout[i].z;
                if (!registry.add(std::move(*w))) {
                    ++report.refused;
                    note("the GM vendor " + defs[i].label + " could not be added to the registry");
                    continue;
                }
                ++report.gm_vendors;
            }
        }
    }

    // Embersprings: the respawn points the data places become actors a player can discover and use
    if (sources.db && sources.captured) {
        std::string respawn_error;
        if (const auto data = sources.db->respawn_data(respawn_error)) {
            respawn::MadeShrines made = respawn::make_shrines(registry, *sources.captured, *data, report.respawn_points, mint, server_id, world_time, note);
            report.shrines_made = made.made;
            report.shrines_no_record = made.no_record;
            report.shrines_refused = made.refused;
            if (made.no_number > 0) note(std::to_string(made.no_number) + " Emberspring(s) stand for a place with no number in the master list: they can be seen and used, not discovered");
            report.shrines = std::move(made.book);
        } else {
            note("no Embersprings: " + respawn_error);
        }
    }
    return report;
}

}  // namespace aoc::worldd::spawns
