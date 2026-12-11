// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  foliage/node_foliage.h  (Nodes, "Node stages": the towns' trees)
//
//  The trees, plants and stones inside a town (its layout, camp or wilderness ground).  The client draws a node's layout foliage itself and names its owner
//  IFA_NodeLayoutReplicator_<node>_<level>_<culture>; a player cuts one of its instances with the same call as a painted one (ServerStartInteractionWithFoliage: the owner, a
//  component of it and an index), and the server answers for it from the same records as the open world's: the instance's GatheringFoliageData, its states, its reward table.  What this
//  adds is the instances' identity and where they stand, which the layout's data gives.
//
//  The identity [R: six harvests of the retail capture, Winstead at level 4: capture_foliage.h; the instances stood 103 to 162 cm from the player that cut them].  The client makes one
//  component for each distinct FoliageType asset of the layout at the node's level: the layout's props by index (those valid for the node: the same filters the scenery's items use),
//  then each prop's asset set members in order, then each definition's FoliageType entries in the order of its ContainedAssets.  A FoliageType's first appearance is its place; the
//  component of place 0 is named IntrepidGatherableFISMC and the one of place k >= 1 IntrepidGatherableFISMC_<k-1>.  Only a FoliageType whose ComponentClass is
//  IntrepidGatherableFISMC makes a component the server knows (the others are drawn and cannot be cut), so the places of the others leave gaps in the names: Winstead at level 4 has 24
//  FoliageTypes, 20 of them cuttable, and the retail state actor's components are base, _0, _2, _4, _6, _7 ... _22 (_1, _3, _5 and _10 are the gaps).  An instance's index is its place
//  among the component's instances, in the order the walk meets them.  A rule that counts the cuttable FoliageTypes only, or sorts them by name, does not give the six captured harvests.
//
//  The place.  An instance stands where its definition's transform puts it, carried by the member's place in the set, the prop's in the layout and the layout's in the world: the node
//  RECORD's place and yaw (the scenery's captured origin is where the replicator actor stands, 6 to 40 m away, and not the layout's frame: the six harvests' trees stood 1 to 1.6 m from
//  their players by the record's, 32 m by the origin).  The retail state actor stands at that origin in x and y and, in z, in the middle of its instances' lowest and highest [R: Winstead
//  L4, 131956 tenths].  The scaffolds of the building sites stand by the same rule (world/building_sites.h).
//
//  The level.  A town shows one level: the client draws the foliage of the level it shows, under that level's owner name.  NodeFoliage follows CityNodes: the owner of the level the node
//  shows is active, the others are not (no client has their state actor, no name finds their instances).  An owner is made once for a level, when it is first shown; the instances of a level
//  a town leaves keep their state in the store and come back as they were.
//
//  What a content.db built before the towns' foliage tables (or without mapc's node_foliage_types.tsv) holds is none of it: load() says so and the towns' trees are seen and not cut.
// ============================================================================
#pragma once

#include "foliage/foliage.h"
#include "world/city_nodes.h"
#include "world/node_layout_data.h"
#include "world/node_wire.h"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace aoc::worldd::foliage {

/// The one class of component whose instances the server answers for.
inline constexpr const char* kCuttableComponentClass = "IntrepidGatherableFISMC";

/// IFA_NodeLayoutReplicator_<node>_<level>_<culture>
std::string node_owner_name(int64_t node, int level, int culture);

class NodeFoliageData {
public:
    /// A FoliageType asset (content.db foliage_type_asset).
    struct Type {
        std::string path;              // /Game/ENV/.../FT_Riverlands_OakMedium_01.FT_Riverlands_OakMedium_01
        std::string component_class;   // IntrepidGatherableFISMC, IntrepidFISMC or "" (the engine's default component)
        std::string def_name;          // the GatheringFoliageData it stands for
        int64_t     def_id = 0;
        bool        cuttable() const { return component_class == kCuttableComponentClass && !def_name.empty(); }
    };
    /// Where a node's place carries a layout (the node record's, cm and degrees).
    struct Place {
        double x = 0, y = 0, z = 0, yaw = 0;
    };
    /// A component of a layout the server answers for.
    struct Component {
        int                                 position = 0;   // among all the layout's FoliageTypes (the cuttable and the others)
        uint32_t                            type = 0;       // index into types()
        std::string                         name;           // IntrepidGatherableFISMC_3
        std::vector<std::array<float, 3>>   at;             // its instances in the order of their index, in the world (cm)
    };
    struct Layout {
        size_t                 types = 0;        // the distinct FoliageTypes of the layout (24 at Winstead, level 4)
        std::vector<Component> components;       // the cuttable ones, by position
        size_t instances() const {
            size_t n = 0;
            for (const Component& c : components) n += c.at.size();
            return n;
        }
    };

    /// Reads foliage_type_asset, node_asset_foliage and node_asset_foliage_instance of content.db (read-only).  nullptr, with `error`, when a table is missing (a file built by a contentc
    /// before the towns' foliage tables) or the tables hold no FoliageType (it was built without mapc's node_foliage_types.tsv).
    static std::unique_ptr<NodeFoliageData> load(const std::string& content_db_path, std::string& error);

    /// The layout's FoliageTypes and their instances for a context, as the client makes them (see above).  `layouts` gives the walk.
    Layout layout(const world::NodeLayoutData& layouts, int64_t layout_guid, const world::LayoutContext& context, const Place& node) const;

    const std::vector<Type>& types() const { return types_; }
    size_t definitions() const { return entries_.size(); }
    size_t entries() const { return entry_count_; }
    size_t instances() const { return points_.size(); }

private:
    struct Entry {
        uint32_t type = 0;
        uint32_t first = 0;    // into points_
        uint32_t count = 0;
    };
    std::vector<Type>                                  types_;
    std::unordered_map<int64_t, std::vector<Entry>>    entries_;    // by node asset definition, in the definition's order
    std::vector<std::array<double, 3>>                 points_;
    size_t                                             entry_count_ = 0;
};

/// Follows the nodes' levels: the town's owner for the level a node shows is in the foliage, active; the others are not.
class NodeFoliage {
public:
    struct Config {
        bool    enabled = true;
        uint8_t culture = 0;                  // Kaelar, as the town's scenery (world/node_scenery.h)
        uint8_t season = world::kSpring;
        bool    captured_origins = true;      // the state actor stands at the replicator's captured origin where the captures have one (world/node_origins.h), else at the node record's place
    };

    /// All must outlive this.
    NodeFoliage(Foliage& foliage, const world::CityNodes& nodes, const world::NodeWire& wire, const world::NodeLayoutData& layouts, const NodeFoliageData& data, Config config);

    /// Makes the owner of every node at its level now, once.  Returns the owners made.
    size_t start();
    /// Call every world tick: follows CityNodes::version() (cheap when nothing changed).  Returns the owners made or switched.
    size_t tick();

    struct Entry {
        int64_t                 node = 0;
        int                     rank = -1;
        int                     level = -1;      // the level the foliage shows (-1: never built)
        std::optional<uint16_t> owner;           // the foliage owner now active (none: the node's layout has nothing to cut at that level)
    };
    const std::map<int64_t, Entry>& entries() const { return entries_; }
    const Entry* entry_of(int64_t node) const;
    uint64_t made() const { return made_; }
    uint64_t switched() const { return switched_; }
    const Config& config() const { return config_; }

private:
    bool show(Entry& e, const world::CityNodeInfo& info, int level);

    Foliage&                     foliage_;
    const world::CityNodes&      nodes_;
    const world::NodeWire&       wire_;
    const world::NodeLayoutData& layouts_;
    const NodeFoliageData&       data_;
    Config                       config_;
    std::map<int64_t, Entry>     entries_;     // by node guid
    uint64_t                     seen_version_ = 0;
    uint64_t                     made_ = 0, switched_ = 0;
    bool                         started_ = false;
};

}  // namespace aoc::worldd::foliage
