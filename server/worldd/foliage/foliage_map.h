// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  foliage/foliage_map.h  (Gathering stage 3, part "Foliage gathering")
//
//  The painted trees, plants and stones of the Riverlands: dist/content/region_foliage.tsv (tools/mapc, `mapc extract`; version 2), 84,218 instances of the region's gatherable
//  foliage.  An instance is named the way the client names it in ServerStartInteractionWithFoliage and in its state actors: the OWNER actor (InstancedFoliageActor_25600_<cx>_<cy>_0:
//  one per 25,600 cm cell, 34 cells have two), the COMPONENT (IntrepidGatherableFISMC_<n>: 10,613 pairs, at most 38 to an owner) and the INDEX in the component's per-instance
//  data.  Those three are the key [R: the retail captures name rows of this file exactly: capture_foliage.h kStarts]; the row's `def_name` is its
//  GatheringFoliageData (the file's def_id is 0 or a state record's for 6,007 rows, so the name decides).
//
//  A row is an index into rows(): the other foliage code works on those indexes (the store's state, a lock, a cell actor's item).  The owners' components are sorted by name as
//  the retail server lists them in an actor's open (FISMC_0, _1, _10, _11 ... _19, _2, _20 ...: byte order).
//
//  The file is read once at start; a damaged line (the wrong column count, a number that is none, a key twice) stops the load with its line number.
//
//  The towns' trees (foliage/node_foliage.h).  A town's layout holds trees, plants and stones too, and the client names their owner IFA_NodeLayoutReplicator_<node>_<level>_<culture>: an owner
//  of a kind of its own, added after the load (add_node_owner) with its components in the order the client made them (not byte order) and its instances after the painted ones in the rows.  A
//  node owner is active while its node shows that level: an instance of an inactive owner is found by no name (the client draws the foliage of the level it shows), and the owner's state
//  actor is out of the world.  The rows are never taken away: the store keeps its numbers, and a town that comes back to a level has its instances as it left them.
// ============================================================================
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace aoc::worldd::foliage {

class FoliageMap {
public:
    struct Row {
        uint32_t def = 0;          // index into def_names()
        uint16_t owner = 0;        // index into owners()
        uint16_t component = 0;    // index into that owner's components
        uint32_t index = 0;        // the instance's index in its component
        float    x = 0, y = 0, z = 0;   // cm
    };
    struct Owner {
        std::string               name;         // InstancedFoliageActor_25600_-41_19_0
        int                       cell_x = 0, cell_y = 0;   // the name's cell (25,600 cm squares)
        int64_t                   z_lo_tenths = 0, z_hi_tenths = 0;   // the lowest and the highest height of its instances, in tenths of a cm (the file's own precision)
        std::vector<std::string>  components;   // IntrepidGatherableFISMC_<n>, sorted by name (a town's: in the order the client made them)
        std::vector<uint32_t>     rows;         // its rows, in the file's order

        // ---- a town's foliage (node != 0): IFA_NodeLayoutReplicator_<node>_<level>_<culture> ----
        int64_t                   node = 0;     // the CityNodeRecord (0: a painted cell)
        int                       level = 0, culture = 0;
        double                    x = 0, y = 0; // where its state actor stands (cm): the layout's origin
        double                    yaw = 0;      // ... and the way it faces (degrees): the layout's, as retail's state actor of a town carries it (a painted cell's faces 0)
        double                    radius_cm = 0;   // from (x, y) to its farthest instance
        int64_t                   z_tenths = 0; // the height of its state actor, in tenths of a cm
        bool                      active = true;
        std::vector<uint32_t>     first_row;    // the first row of each component (its rows are consecutive, in the order of their index)
        std::vector<uint32_t>     counts;       // ... and how many it has
        std::vector<uint16_t>     by_name;      // the components' places sorted by name (find looks a name up here: the list itself is in the client's order)

        /// Where retail puts the cell's state actor in z: the middle of its instances' lowest and highest, in tenths of a cm (SerializeNewActor's location is at scale 10).  [R: the seven
        /// cells of the retail capture's login and a later one's, nine of nine to the tenth of a cm: the file's own precision, so a half tenth is cut off]
        int64_t centre_z_tenths() const { return node != 0 ? z_tenths : (z_lo_tenths + z_hi_tenths) >> 1; }
        /// ... and the whole cm that ReplicatedMovement (an AActor's: a whole number) carries: the nearest cm, a tie going down [R: 1198's cell (-31, 16) is 12807.5 in the header and 12807 in the block].
        int64_t centre_z_cm() const {
            const int64_t t = centre_z_tenths() + 4;
            return t >= 0 ? t / 10 : -((-t + 9) / 10);
        }
    };

    /// The cell's size in cm: the owners' names say it (InstancedFoliageActor_25600_...).
    static constexpr double kCellCm = 25600.0;

    /// nullopt, with `error` naming the line, for a file that is missing or damaged.
    static std::optional<FoliageMap> load(const std::string& path, std::string& error);
    static std::optional<FoliageMap> parse(std::string_view text, std::string& error);

    const std::vector<Row>&         rows() const { return rows_; }
    const std::vector<Owner>&       owners() const { return owners_; }
    const std::vector<std::string>& def_names() const { return def_names_; }
    size_t                          components() const { return components_; }
// C-Y-B.C.O.A

    /// The row an instance is, by the names the client sends; nullopt when there is none (a town's instance too while its owner is inactive).
    std::optional<uint32_t> find(std::string_view owner, std::string_view component, uint32_t index) const;
    std::optional<uint16_t> owner_of(std::string_view name) const;
    /// The center of an owner's cell in cm: ((cx + 0.5) * 25,600, (cy + 0.5) * 25,600); a town's owner stands at its layout's origin.
    void cell_center(uint16_t owner, double& x, double& y) const;

    // ---- the towns' trees ----
    /// One component of a town's owner: its name, the foliage def its instances stand for (the GatheringFoliageData's name) and where each instance stands (cm).
    struct NodeComponent {
        std::string                          name;       // IntrepidGatherableFISMC_3
        std::string                          def_name;   // Tree_Ash_Medium_1
        std::vector<std::array<float, 3>>    at;         // the instances in the order of their index
    };
    struct NodeOwner {
        std::string                  name;      // IFA_NodeLayoutReplicator_108646108518008_4_0
        int64_t                      node = 0;
        int                          level = 0, culture = 0;
        double                       x = 0, y = 0;   // the state actor's place: the layout's origin
        double                       yaw = 0;        // degrees: the way the layout faces
        std::vector<NodeComponent>   components; // in the order the client made them: the actor lists them so
    };
    /// Adds a town's owner and its rows (after the others: row numbers never change).  It starts active.  nullopt, with `error`, when the name is taken, the owner has no component or a limit of
    /// the 16-bit indexes is passed.
    std::optional<uint16_t> add_node_owner(NodeOwner owner, std::string& error);
    /// The town's owner for a level, active or not.
    std::optional<uint16_t> node_owner(int64_t node, int level, int culture) const;
    void set_active(uint16_t owner, bool active) { owners_[owner].active = active; }
    bool active(uint16_t owner) const { return owners_[owner].active; }
    /// Whether the row's owner is active (a painted cell always is).
    bool row_active(uint32_t row) const { return owners_[rows_[row].owner].active; }
    size_t node_owners() const { return node_owners_; }
    size_t node_rows() const { return node_rows_; }

    std::string describe() const;

private:
    static uint64_t key_of(uint16_t owner, uint16_t component, uint32_t index) { return (static_cast<uint64_t>(owner) << 48) | (static_cast<uint64_t>(component) << 32) | index; }

    std::vector<Row>                          rows_;
    std::vector<Owner>                        owners_;
    std::vector<std::string>                  def_names_;
    std::unordered_map<std::string, uint32_t> def_by_name_;
    std::unordered_map<std::string, uint16_t> owner_by_name_;
    std::unordered_map<uint64_t, uint32_t>    row_by_key_;   // the painted cells' rows (a town's are found by arithmetic: Owner::first_row)
    size_t                                    components_ = 0;
    size_t                                    node_owners_ = 0, node_rows_ = 0;
};

}  // namespace aoc::worldd::foliage
