// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  spawns/camp_props.h  (City Nodes, the Wilderness camp)
//
//  The props of a goblin camp: the tents, the banner, the totems and the tower top that the data puts among a node's goblins.  They are population points like the goblins, but their
//  assets are no pawn: an asset's AssetRef is the path of a STATIC MESH ("/Game/ENV/Races/World_Props/Sotari/Structures/Meshes/Sotari_Tent01.Sotari_Tent01": the mesh object, not a Blueprint's class;
//  its ArchetypePath is the synthetic "Default__Sotari_Tent01_C" the data tools make for every asset).  The client draws such a point as an AAoCStaticMeshActor whose StaticMeshComponent
//  replicates the mesh it shows (UStaticMeshComponent::StaticMesh), at the place and scale of the point: the actor's class has no other property and no function, and nothing interacts with it.
//
//  The population used to drop them: some are tagged npc.type.prop (the spawn filter's Why::Prop) and the others are untagged and find no template (NotPawn).  Now a point whose every candidate asset is
//  such a mesh is kept (spawns/population.cpp spawn_point marks it DataSpawn::camp_prop; spawns/node_population.cpp hands the selection's props apart from its people) and the live manager makes an actor
//  of it (spawns/area_loader.h make_camp_prop_actor), keeps it across a level change by its identity like a person, and takes it away with the point.
//
//  Their height.  A prop's instance says SnapToGround (the people's say ExactLocation, and so do the nine props of Aldric's Mount, which lie within 33 cm of their ground): the data's height is only a first guess, so the manager stands each prop on the ground under its place
//  (NodePopulations::Hooks::terrain; PlayerWorld::start_node_people).  Inside a town's footprint that ground is the town's floor, the platform the client shows (or the hill of the landscape that
//  pokes through it: PlayerWorld::bowl_floor_at); the baked landscape there is the pit about 50 m under the platform, and a prop stood on it is never seen.  Only outside every footprint is the baked
//  landscape the answer.  With no town platforms file, or where neither has a height, the prop keeps the data's height (the data puts it on the platform).  The open world's props stand on the baked
//  landscape under their place by the same rule (PlayerWorld::start_open_camp_props, which runs after the ground and the platforms are loaded); with no ground file they keep the data's height.  The camps
//  that stand on a ruin (a floor, a roof, a stair), a heap, a rock or a cliff stand on that surface's top instead: its height is a row of spawns/camp_prop_heights.h (tools/capture/gen_camp_prop_heights.py writes it from
//  the extracted geometry, and a prop with no surface at all is a row that leaves it out), because the placed meshes are not in the server at run time.
//
//  Where.  The nodes named below show their camps' props: the five towns.  Winstead's two camps give 10 props, New Aela's and Joeva's camp 10 each, Halcyon's and Miraleth's two camps 18 each
//  (66 in all); the sets the node's layout holds and their node filter choose them.  The open world's camps show theirs: only the sets named in kCampPropSets (nineteen camps of the Riverlands, 319 points,
//  315 of which stand), judged by the area's own filter like every other point of the Riverlands.  The area's props are made by PlayerWorld::start_open_camp_props, after the ground is loaded.
//  What is a camp prop.  The assets whose AssetRef lies in the Sotari structures' mesh folder: the tents (Sotari_Tent01, Sotari_Tent02 and their double-size copies, the lean-to), the banner, the
//  totem and the tower top.  Every other asset keeps the filter's and the templates' verdict.
// ============================================================================
#pragma once

#include "content/content_db.h"

#include <string_view>

namespace aoc::worldd::spawns {

/// The city nodes (by record name) whose goblin camps show their props.
inline constexpr std::string_view kCampPropNodes[] = {"Verra_RVR_Winstead", "Verra_RVR_NewAela", "Verra_RVR_Joeva", "Verra_RVR_Halcyon", "Verra_RVR_Miraleth"};

inline bool camp_props_at(std::string_view node_record_name) {
    for (const std::string_view n : kCampPropNodes) {
        if (n == node_record_name) return true;
    }
    return false;
}

/// The open world's goblin, minotaur and cyclops camps (by record name of their PopulationSet) whose props are shown.  Only their mesh points are kept: the creatures, fires and red goblin banners (a
/// Blueprint, not a mesh) of the same sets are judged as before, and no other set of the Riverlands is on the list.  A name that is not a set of the data shows nothing (the area test fails on it).
inline constexpr std::string_view kCampPropSets[] = {
    "RVR_Small_POIs_2nd_Sword_Goblin_Encampment",
    "PopSet_Samias_Hope_North_Goblin_Props_01",
    "PopSet_Halcyon_West_Wilderness_Tents",
    "RVR_Small_POIs_Jarraks_Throne_Goblin_Props",
    "RVR_Killing_Fields_Goblin_Destructible_Props",
    "RVR_Lake_Bountiful_Minotaur_Island",
    "RVR_Steel_Bloom_Island_Minotaur_Camp_Props",
    "PopSet_Wilderness_Sephillion_West_Tents",
    "RVR_Oakenbane_Goblin_Destructibles_Outer",
    "Ursine_Goblin_Lvl_15_Outskirts_Camp",
    "RVR_Cyclops_Altar_Destructibles",
    "RVR_Small_PoI_KyronDun_Destructibles",
    "RVR_Small_PoI_Minotaur_Titans_Ring_Destructibles",
    "RVR_Aelan_Ruins_Upper_Goblin_Destructibles",
    "RVR_AldricsMount_ThunderSteppesProps",
    "RVR_Citadel_Wilds_Goblin_Props",
    "RVR_Daragal_Goblin_Props",
    "RVR_Hall_of_Judication_Destructibles",
    "RVR_Small_PoI_Goblin_Korra'Loch_Destructibles",
};

inline bool camp_props_in_set(std::string_view set_record_name) {
    for (const std::string_view n : kCampPropSets) {
        if (n == set_record_name) return true;
    }
    return false;
}

/// The folder of the Sotari structures' static meshes: an asset whose AssetRef is in it is a mesh (it names the mesh object itself).
inline constexpr std::string_view kCampPropMeshFolder = "/Game/ENV/Races/World_Props/Sotari/Structures/Meshes/";

inline bool is_camp_prop_asset(const content::NpcAssetRow& asset) { return std::string_view(asset.asset_ref).substr(0, kCampPropMeshFolder.size()) == kCampPropMeshFolder; }

/// The component the AStaticMeshActor of the engine makes for its mesh (CreateDefaultSubobject "StaticMeshComponent0"); the client finds it by this name in the actor it spawns.
inline constexpr std::string_view kStaticMeshComponentName = "StaticMeshComponent0";

}  // namespace aoc::worldd::spawns
