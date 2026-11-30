// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  npc/motion_table.h  (plan E1, stage 2)
//
//  What each NPC archetype's Blueprint says about the creature it makes, as tools/mapc read it from the game's containers
//  (dist/content/npc_motion.tsv, one line per Blueprint whose class descends from NPCPawn_C: 2,169 of them):
//
//    stands and moves   the capsule's half height and radius, CharacterMovement's speeds and rotation rate, the default movement mode
//    is made of         the Blueprint's parent classes, its DefaultScale, its StartingAlignments (the records a creature opens with) and its tags
//
//    draws              (plan E1, stage 3, columns 14 to 17) the SkeletalMesh and AnimClass its CharacterMesh0 resolves along the archetype chain, whether a
//                       material it overrides is the engine's placeholder and whether it is hidden: the spawn filter's "no valid visuals"
//    fights             (columns 18 to 21) the stat initializer lists its StatsComponent names, the StatDistribution weights, the elite ranks and the reward tables
//    carries            (column 25) its GameplayTags, from the nearest class on the chain that sets them
//
//  The level a Blueprint names for itself is not a column of that file: dist/content/npc_levels.tsv (tools/npcabilities) lists it, and `load_levels` reads it beside the Blueprints.
//
//  A Blueprint with no line is not a pawn (a prop, a banner, a tent): worldd cannot open it as an NPC.
//
//  An NPC's origin is its capsule's centre: it stands one half height (times the actor's scale) above its ground.  In the retail captures a wolf and
//  a bear stand 96 cm above the ground (Blueprint 88, scale 1.09), a Rabid 62 to 66 (Blueprint 66), a Bonebinder 144 (Blueprint 88, scale 1.64), a
//  player 98.
//
//  A table that is missing or that has no line for an archetype gives the Blueprint defaults of NPCPawn (half height 88, radius 34, walk speed 600),
//  and says so in the log once: the NPCs then stand at the ground plus 88.
// ============================================================================
#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include <cstdint>

namespace aoc::worldd::npc {

struct MotionStats {
    double half_height = 88.0;     // cm
    double radius = 34.0;
    double max_walk_speed = 600.0; // cm/s
    double max_run_speed = 600.0;
    double max_acceleration = 2048.0;
    double rotation_rate_yaw = 360.0;   // degrees per second
    // what the Blueprint is made of (columns 7 to 13 of the file)
    std::string          parents;            // the parent classes, nearest first, comma separated ("Goblin_C,NPCPawn_C")
    double               default_scale = 1.0;
    std::vector<int64_t> alignments;         // StartingAlignments: CharacterAlignment record guids
    std::string          move_mode;          // DefaultCharacterMovementMode ("EMovementMode::MOVE_NavWalking")
    double               fly_speed = 0;      // CharacterMovement's MaxFlySpeed (0: the Blueprint sets none)
    std::string          tags;               // the actor's Tags (AActor::Tags) along the class chain, comma separated: "Boss" marks a boss
    // what the Blueprint draws (columns 14-17; a file with 13 columns has none of this: every Blueprint is then taken to draw)
    bool                 has_visuals_columns = false;
    std::string          mesh;               // the SkeletalMesh of CharacterMesh0 ("SkeletalMesh'SK_NPC_Wolf_A_0'"; "" none)
    std::string          anim;               // its AnimClass ("" none: the mesh shows in a T-pose)
    bool                 placeholder = false;   // one of its overridden materials is the engine's pink placeholder
    bool                 hidden = false;        // the actor or its mesh is hidden
    // what it fights with (columns 18-21; zero when the file has 13 or 17 columns)
    bool                 has_combat_columns = false;
    int64_t              base_list = 0, list1 = 0, list2 = 0;   // BaseStatInitializer, StatInitializerList1 (NPC_Base), StatInitializerList2 (the elite scalar)
    int                  dist[8] = {10, 10, 10, 10, 10, 10, 10, 10};   // StatDistribution: Constitution, Strength, Dexterity, Mentality, Intelligence, Wisdom, MaxHealth, MaxMana
    std::vector<std::pair<int, int>> elite;   // EliteLevelRanks: (level, rank)
    std::vector<int64_t> rewards;            // the RewardTables of the Blueprint's Rewards
    // what moves its body when something other than its legs does (columns 22 to 24; -1: no Blueprint on its chain sets it and the engine's defaults stand, or the file has 21 columns or fewer)
    double               ground_friction = -1.0, braking_deceleration = -1.0, mass = -1.0;
    /// The actor's GameplayTags (an FGameplayTagContainer: "character.arcana.animatedArmor.knight", "affiliation.cultist") of the nearest class on the Blueprint's chain whose default object sets them,
    /// comma separated (column 25; empty where no class sets any, or when the file has 24 columns or fewer).  The specific tag of a creature is often on a parent class: a child sets none of its own.
    std::string          gameplay_tags;
    /// The mesh is the player's master mesh: the body is merged at run time from an NPCAppearanceComponent, which a generic open does not carry.
    bool appearance_dependent() const { return mesh.find("SK_PC_MASTER") != std::string::npos; }
};
// (C | O | A + Cyb)

class MotionTable {
public:
    /// Loads the file; false with `error` when it is missing or malformed (the table stays empty).
    bool load(const std::string& path, std::string& error);
    /// Parses the file's text (the tests).
    bool parse(const std::string& text, std::string& error);

    /// The line of `archetype_path` ("/Game/.../Wolf.Default__Wolf_C"); none when the table has no such line.
    std::optional<MotionStats> find(const std::string& archetype_path) const;
    /// The line, or the defaults.
    MotionStats get(const std::string& archetype_path) const;
    /// Every line, by archetype path.
    const std::map<std::string, MotionStats>& rows() const { return rows_; }
    size_t size() const { return rows_.size(); }
    bool empty() const { return rows_.empty(); }
    /// Whether the loaded file has the gameplay_tags column (a file written before it was added has none: every row's `gameplay_tags` is then empty).
    bool has_gameplay_tags() const { return has_gameplay_tags_; }

    /// Loads the level each pawn Blueprint names for itself (dist/content/npc_levels.tsv: blueprint, level, source), the first Level its BaseCharacterInfo component sets along the component's
    /// archetypes and the parent Blueprints' components.  False with `error` when the file is missing or malformed (no Blueprint then names a level).  Independent of `load` and `parse`.
    bool load_levels(const std::string& path, std::string& error);
    /// Parses the file's text (the tests).
    bool parse_levels(const std::string& text, std::string& error);
    /// The level `archetype_path` names for itself; 0 when it names none, when the file has no line for it, or when no levels are loaded.
    int  blueprint_level(const std::string& archetype_path) const;
    /// Whether a levels file is loaded, how many Blueprints it lists and how many of them name a level above 0 (for the log).
    bool   has_levels() const { return has_levels_; }
    size_t levels() const { return levels_.size(); }
    size_t levels_named() const { return levels_named_; }

private:
    std::map<std::string, MotionStats> rows_;
    bool                               has_gameplay_tags_ = false;
    std::map<std::string, int>         levels_;
    size_t                             levels_named_ = 0;
    bool                               has_levels_ = false;
};

/// What a creature notices and how far it follows (dist/content/npc_senses.tsv and npc_aggro_curves.tsv, tools/npcabilities): the settings of its Blueprint's intelligence
/// component along the Blueprint's parents, in centimetres.  A negative number or an empty text is "no Blueprint on the chain sets it": the game's own default then stands.
struct SensesRow {
    double      aggro_radius = -1;       // how far it can notice anyone at all (before the level curve)
    std::string aggro_curve;             // the curve that scales that radius by the creature's level ("" none)
    double      link_radius = -1;        // a pack: creatures this close to one that notices someone join in
    int         sight = -1;              // 1: it sees (a cone in front of it), 0: it does not
    double      sight_radius = -1, sight_vertical = -1, sight_cone = -1;   // vertical: how far above or below it can see (0: no limit); cone: the half angle either side of its facing, degrees
    int         hearing = -1;            // 1: it hears (all round), 0: it does not
    double      hearing_radius = -1, hearing_vertical = -1;
    double      threat_cooldown = -1;
    double      pc_interval = -1;        // seconds between its looks for players
    double      leash_distance = -1;     // how far a fight may take it from where the fight began
    int         detect_players = -1;
    bool        leash_at_fight_start = false;   // its tree saves the place a fight began as its leash location
};

class SensesTable {
public:
    /// Loads the two files; false with `error` when the senses file is missing or malformed (the table stays empty).  A missing curves file only leaves every factor at 1.
    bool load(const std::string& senses_path, const std::string& curves_path, std::string& error);
    /// Parses the files' text (the tests).
    bool parse(const std::string& senses_text, const std::string& curves_text, std::string& error);

    /// The line of `archetype_path` ("/Game/.../Wolf.Default__Wolf_C"); null when the table has no such line.
    const SensesRow* find(const std::string& archetype_path) const;
    /// What the curve says at `level` (1 to 100; beyond the last the last stands); 1 for no curve or an unknown name.
    double curve_factor(const std::string& curve, int level) const;
    size_t size() const { return rows_.size(); }
    bool empty() const { return rows_.empty(); }

private:
    std::map<std::string, SensesRow>           rows_;
    std::map<std::string, std::vector<double>> curves_;
};

}  // namespace aoc::worldd::npc
