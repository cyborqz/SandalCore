// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  spawns/minion_spawn.h
//
//  The actor of a creature that another creature brings into the world (combat/summon.h): its open, its place in the registry and in the NPCs' world.  It is made the way the Summoner's pet is
//  (session/player_pets.cpp): a Blueprint with no population row of its own (Spider_MiniFrost has none) is opened from the plain template of its archetype path alone (GenericNpcs::template_for with
//  an NpcAssetRow that holds only the path), and the owner relation is written as the pet's is: the creature's Instigator, its owner's name (UNPCInfo.CreatureOwnerName) and guid
//  (UNPCSecondaryInfo.CreatureOwnerGuid), and its alignments, which inherit what its owner is (without them the client finds no relation between the two).  No recording shows a creature opened so:
//  tests/combat_summon_open_tests.inc reads the open back and compares it with the plain Spider's and the pet's.
//
//  The owner here is a creature, so the owner's words are its UNPCInfo.CharacterGuid, its name the one its open carries, and its alignments the ones its AlignmentComponent holds.  Header only.
// ============================================================================
#pragma once

#include "bootstrap/constants.h"
#include "combat/summon.h"
#include "npc/area_npcs.h"
#include "npc/motion_table.h"
#include "npc/npc_world.h"
#include "spawns/captured_spawns.h"
#include "spawns/generic_npc.h"
#include "world/actor_registry.h"

#include <array>
#include <cstdint>
#include <string>
#include <utility>

#include <spdlog/spdlog.h>

namespace aoc::worldd::spawns {

/// What the actor of a brought creature is made of: the templates, the registry it joins, the NPCs' world that moves it (null: it stands) and the Blueprints' table.
struct MinionWorld {
    const GenericNpcs*      generic = nullptr;
    world::ActorRegistry*   registry = nullptr;
    npc::NpcWorld*          npcs = nullptr;
    const npc::MotionTable* motion = nullptr;
    Minter                  mint;
    uint32_t                server_id = 0;
};

namespace minion_detail {

/// The four words of an NPC actor's UNPCInfo.CharacterGuid, the FGuid it is known by.
inline std::array<uint32_t, 4> character_guid(const world::WorldActor& a) {
    std::array<uint32_t, 4> words = {0, 0, 0, 0};
    const char* names[4] = {"CharacterGuid.A", "CharacterGuid.B", "CharacterGuid.C", "CharacterGuid.D"};
    for (const repl::Subobject& s : a.actor.subobjects) {
        if (!s.obj.schema || std::string(s.obj.schema->name) != "UNPCInfo") continue;
        for (int i = 0; i < 4; ++i) {
            const repl::Value* v = s.obj.state.get(*s.obj.schema, names[i]);
            const int64_t* n = v ? v->get_if<int64_t>() : nullptr;
            if (n) words[static_cast<size_t>(i)] = static_cast<uint32_t>(static_cast<int32_t>(*n));
        }
        break;
    }
    return words;
}

/// The alignments an NPC actor's AlignmentComponent holds (empty: none).
inline repl::AlignmentContainer alignments_of(const world::WorldActor& a) {
    for (const repl::Subobject& s : a.actor.subobjects) {
        if (!s.obj.schema || std::string(s.obj.schema->name) != "UAlignmentComponent") continue;
        if (const repl::Value* v = s.obj.state.get(*s.obj.schema, "Alignments")) {
            if (const auto* c = v->get_if<repl::AlignmentContainer>()) return *c;
        }
    }
    return {};
}

}  // namespace minion_detail

/// Makes the creature of `r` and puts it into the world.  Returns its actor id; 0, with `error`, when it cannot be made.
inline uint64_t make_minion(const MinionWorld& w, const combat::MinionRequest& r, std::string& error) {
    if (!w.generic || !w.registry || !w.mint) {
        error = "the world has no templates to make a creature from";
        return 0;
    }
    content::NpcAssetRow asset;
    asset.archetype_path = r.archetype;
    const OpenTemplate* open = w.generic->template_for(asset);
    if (!open) {
        error = "the Blueprint template is unavailable (load npc_motion.tsv and the area): " + r.archetype;
        return 0;
    }
    const auto motion = w.motion ? w.motion->find(r.archetype) : std::nullopt;
    const double foot = motion ? motion->half_height * motion->default_scale : 88.0;
    InstanceParams p;
    p.x = r.x;
    p.y = r.y;
    p.z = r.z + foot;   // the ground under it and its capsule's half height, as the pet is put
    p.yaw_degrees = r.yaw_degrees;
    p.world_time = w.registry->clock();
    p.server_id = w.server_id;
    p.level = r.level;
    p.name = r.name;
    p.clear_population = true;   // no population row names it: the client would apply a record that is not there
    auto made = instantiate(*open, w.mint, p, error);
    if (!made) return 0;
    made->npc.source = world::Source::Runtime;
    made->npc.home_x = r.x;
    made->npc.home_y = r.y;
    made->npc.home_z = r.z + foot;
    made->npc.respawn_rule = "NoRespawn";
    const world::WorldActor* creator = w.registry->find(r.creator);
    if (creator) {
        // the owner relation, as the pet has it (session/player_pets.cpp): [modelled for a creature owner: no recording opens one]
        const std::array<uint32_t, 4> words = minion_detail::character_guid(*creator);
        const repl::AlignmentContainer owner_alignments = minion_detail::alignments_of(*creator);
        repl::Actor& actor = made->actor;
        actor.obj.state.set(*actor.obj.schema, "Instigator", repl::Value(creator->actor.guid));
        for (repl::Subobject& s : actor.subobjects) {
            if (!s.obj.schema) continue;
            const std::string cls = s.obj.schema->name;
            auto set = [&](const char* path, repl::Value value) { return s.obj.state.set(*s.obj.schema, path, std::move(value)); };
            const std::string& owner_name = r.owner_name.empty() ? creator->npc.name : r.owner_name;
            if (cls == "UNPCInfo" && !owner_name.empty()) set("CreatureOwnerName", repl::Value::str(owner_name));
            if (cls == "UAlignmentComponent") {
                // it inherits what its owner is, and the character instance of its own alignments names its owner too
                set("InheritedAlignments", repl::Value(owner_alignments));
                const repl::Value* held = s.obj.state.get(*s.obj.schema, "Alignments");
                repl::AlignmentContainer alignments = held && held->get_if<repl::AlignmentContainer>() ? *held->get_if<repl::AlignmentContainer>() : repl::AlignmentContainer{};
                const repl::GuidValue owner{words[0], words[1], words[2], words[3]};
                bool named = false;
                for (auto& inst : alignments.instances) {
                    if (inst.key != bootstrap::kAlignmentKeyCharacter) continue;
                    inst.guids.push_back(owner);
                    named = true;
                }
                if (!named) alignments.instances.push_back({bootstrap::kAlignmentKeyCharacter, {owner}});
                set("Alignments", repl::Value(std::move(alignments)));
            }
            if (cls == "UNPCSecondaryInfo") {
                const char* paths[] = {"CreatureOwnerGuid.A", "CreatureOwnerGuid.B", "CreatureOwnerGuid.C", "CreatureOwnerGuid.D"};
                for (size_t i = 0; i < 4; ++i) set(paths[i], repl::Value::i64(static_cast<int32_t>(words[i])));
            }
        }
    }
    const uint64_t id = made->id;
    if (!w.registry->add(std::move(*made))) {
        error = "the actor registry refused the creature";
        return 0;
    }
    if (w.npcs && w.motion) {
        if (const world::WorldActor* a = w.registry->find(id)) {
            npc::NpcMotionSetup setup = npc::make_setup(*a, *w.motion, nullptr, nullptr, npc::SpeedModel{});
            setup.ambient = npc::Ambient::Stationary;   // it exists to fight: it stands until it has someone to fight
            setup.foot_offset = foot;
            setup.home_yaw = r.yaw_degrees;
            w.npcs->add(id, setup);
        }
    }
    return id;
}

}  // namespace aoc::worldd::spawns
