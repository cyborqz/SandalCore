// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  spawns/quest_object_classes.h
//
//  What class each quest object's Blueprint derives from.  A quest object is made from a recorded one (spawns/generic_npc.h, prop_template), and the recorded one is an actor of the
//  state machine class (InteractableStateMachineBase): its open carries that class's own properties (handles 19 to 29) after the actor's 18.  The client reads an open with the layout of the
//  class its Blueprint derives from, and a property its class does not have closes the connection ("Invalid property terminator handle", at handle 19 for a Blueprint of the plain actor).
//  So the recorded properties may be sent only for a Blueprint whose parent class is the state machine's, and what a Blueprint is the child of is the game's own data: the parent
//  class its asset names, followed along the Blueprints it derives from up to the first native class.
//
//  One row for each Blueprint the quest object spawner can be asked for (the folders prop_template admits, the Blueprints whose population instance names a quest object's interactable
//  definition, and the two recorded quest objects): its archetype path and its parents, nearest first, the native class last, as the game's assets give them.  A Blueprint with no row is left
//  out of the world and the loader says so; test_worldd_area names every quest object of the data that has none, so a game update that adds one fails there with its name.
//
//    InteractableStateMachineBase   the state machine's open as recorded (29 properties)
//    Actor                          a plain actor: the actor's 18 properties and no interactable component (the forge furnace, the corrupted flora)
//    TrackedInteractableActor       the warehouse mailbox: the actor's 18 properties and four guid words (22), which prop_template has its own case for
// ============================================================================
#pragma once

#include <cstddef>
#include <string_view>

namespace aoc::worldd::spawns {

inline constexpr std::string_view kStateMachineClass = "InteractableStateMachineBase";
inline constexpr std::string_view kPlainActorClass = "Actor";
inline constexpr std::string_view kMailboxActorClass = "TrackedInteractableActor";

struct QuestObjectClass {
    std::string_view archetype_path;
    std::string_view parents;   // comma separated, nearest first, the native class last
};

inline constexpr QuestObjectClass kQuestObjectClasses[] = {
    {"/Game/DesignAssets/Interactables/Quest/FTUE/FTUE_0010_Crate.Default__FTUE_0010_Crate_C",
     "InteractableStateMachineBase"},
    {"/Game/DesignAssets/Interactables/Quest/FTUE/FTUE_1405_AvenmoorHistory.Default__FTUE_1405_AvenmoorHistory_C",
     "InteractableStateMachineBase"},
    {"/Game/DesignAssets/Interactables/Quest/FTUE/FTUE_1405_CorruptedRoot.Default__FTUE_1405_CorruptedRoot_C",
     "InteractableStateMachineBase"},
    {"/Game/DesignAssets/Interactables/Quest/FTUE/FTUE_1420_StolenFlatbreadCrates.Default__FTUE_1420_StolenFlatbreadCrates_C",
     "InteractableStateMachineBase"},
    {"/Game/DesignAssets/Interactables/Quest/FTUE/FTUE_Crate.Default__FTUE_Crate_C",
     "InteractableStateMachineBase"},
    {"/Game/DesignAssets/Node/ServiceBuildings/Default/Warehouse/KAE/Mailbox.Default__Mailbox_C",
     "TrackedInteractableActor"},
    {"/Game/DesignAssets/Node/ServiceBuildings/ServiceBuilding_Scaffolding.Default__ServiceBuilding_Scaffolding_C",
     "InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/ArcQuestAssets/JUN_HAR_ARCQ_1200_APlaceGoneQuiet/JUN_HAR_ARCQ_1200_CorruptedFlora.Default__JUN_HAR_ARCQ_1200_CorruptedFlora_C",
     "Actor"},
    {"/Game/DesignAssets/Quests/ArcQuestAssets/JUN_HAR_ARCQ_1204_EchoesOfTheUnbroken/JUN_HAR_ARCQ_1204_ForgingFurnace.Default__JUN_HAR_ARCQ_1204_ForgingFurnace_C",
     "Actor"},
    {"/Game/DesignAssets/Quests/ArcQuestAssets/SAN_HAR_QST_1310_SuppQ2_OutofTime/SAN_HAR_QST_1310_SuppQ2_OutofTime_Catalyst.Default__SAN_HAR_QST_1310_SuppQ2_OutofTime_Catalyst_C",
     "InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/ArcQuestAssets/SAN_HAR_QST_1310_SuppQ2_OutofTime/SAN_HAR_QST_1310_SuppQ2_OutofTime_Gauntlet.Default__SAN_HAR_QST_1310_SuppQ2_OutofTime_Gauntlet_C",
     "InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/ArcQuestAssets/SAN_HAR_QST_1310_SuppQ2_OutofTime/SAN_HAR_QST_1310_SuppQ2_OutofTime_Merephet.Default__SAN_HAR_QST_1310_SuppQ2_OutofTime_Merephet_C",
     "InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/ArcQuestAssets/SAN_HAR_QST_1310_SuppQ2_OutofTime/SAN_HAR_QST_1310_SuppQ2_OutofTime_Urn.Default__SAN_HAR_QST_1310_SuppQ2_OutofTime_Urn_C",
     "InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/ArcQuestAssets/SAN_HAR_QST_1313_SuppQ5_HerosPursuit/SAN_HAR_QST_1313_SuppQ5_HerosPursuit_ChannelDevice.Default__SAN_HAR_QST_1313_SuppQ5_HerosPursuit_ChannelDevice_C",
     "InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/BaseObjects/Generic_Interactable_NoMesh.Default__Generic_Interactable_NoMesh_C",
     "InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/SidequestAssets/1219_Supp2_TheSirenBelow/1219_Supp2_TheSirenBelow_Banner.Default__1219_Supp2_TheSirenBelow_Banner_C",
     "BASE_Despawning_Interactable_Sparkly_C,InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/SidequestAssets/AA_Generic_Props/Prop_Kaelar_Male_Corpse.Default__Prop_Kaelar_Male_Corpse_C",
     "InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/CSQ_FTUE_INT_DjinnPedestal.Default__CSQ_FTUE_INT_DjinnPedestal_C",
     "Example_Despawning_Interactable_C,InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/CSQ_INT_Brazier_AshenPyre.Default__CSQ_INT_Brazier_AshenPyre_C",
     "BASE_Despawning_Interactable_Sparkly_C,InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/CSQ_INT_ClosedBook.Default__CSQ_INT_ClosedBook_C",
     "Example_Despawning_Interactable_C,InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/CSQ_INT_DSP_DeadBody.Default__CSQ_INT_DSP_DeadBody_C",
     "Example_Despawning_Interactable_C,InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/CSQ_INT_DSP_FoodRations.Default__CSQ_INT_DSP_FoodRations_C",
     "Example_Despawning_Interactable_C,InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/CSQ_INT_DSP_GoblinCageTent.Default__CSQ_INT_DSP_GoblinCageTent_C",
     "Example_Despawning_Interactable_C,InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/CSQ_INT_DSP_InvisibleDPO_SparklyBlue.Default__CSQ_INT_DSP_InvisibleDPO_SparklyBlue_C",
     "Example_Despawning_Interactable_C,InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/CSQ_INT_DSP_SparklyRock_Red.Default__CSQ_INT_DSP_SparklyRock_Red_C",
     "Example_Despawning_Interactable_C,InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/CSQ_INT_DSP_VFX_ToxicFumes.Default__CSQ_INT_DSP_VFX_ToxicFumes_C",
     "Example_Despawning_Interactable_C,InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/HAR_TUR_Coral01.Default__HAR_TUR_Coral01_C",
     "BASE_Despawning_Interactable_Sparkly_C,InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/HAR_TUR_CoralSpire.Default__HAR_TUR_CoralSpire_C",
     "BASE_Despawning_Interactable_Sparkly_C,InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/HAR_TUR_SkeletonPike.Default__HAR_TUR_SkeletonPike_C",
     "BASE_Despawning_Interactable_Sparkly_C,InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/SidequestAssets/SQ_0090_TruthAndArbitration/SQ_0091_SwordOfJudication_Piece_1.Default__SQ_0091_SwordOfJudication_Piece_1_C",
     "InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/StoryArcAssets/MA_0004_BloodStillDue/INteracts/AncientTablet.Default__AncientTablet_C",
     "InteractableStateMachineBase"},
    {"/Game/DesignAssets/Quests/StoryArcAssets/SA_0021_Sephillion_1/LeverPawnBP_Seph_Event_0022.Default__LeverPawnBP_Seph_Event_0022_C",
     "InteractableStateMachineBase"},
};

/// The parents of the Blueprint at `archetype_path`, comma separated, the native class last; "" when the table has no row for it.
inline std::string_view quest_object_parents(std::string_view archetype_path) {
    for (const QuestObjectClass& row : kQuestObjectClasses) {
        if (row.archetype_path == archetype_path) return row.parents;
    }
    return {};
}

/// The native class the Blueprint at `archetype_path` derives from (the last of its parents); "" when the table has no row for it.
inline std::string_view quest_object_native_class(std::string_view archetype_path) {
    const std::string_view parents = quest_object_parents(archetype_path);
    const size_t comma = parents.rfind(',');
    return comma == std::string_view::npos ? parents : parents.substr(comma + 1);
}

/// Whether the Blueprint at `archetype_path` derives from `cls` (one of its parents, by class name); false when the table has no row for it.
inline bool quest_object_derives_from(std::string_view archetype_path, std::string_view cls) {
    std::string_view rest = quest_object_parents(archetype_path);
    while (!rest.empty()) {
        const size_t comma = rest.find(',');
        if (rest.substr(0, comma) == cls) return true;
        if (comma == std::string_view::npos) break;
        rest.remove_prefix(comma + 1);
    }
    return false;
}

}  // namespace aoc::worldd::spawns
