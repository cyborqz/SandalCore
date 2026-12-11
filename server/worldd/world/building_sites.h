// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/building_sites.h  (Nodes: the building sites' scaffolds)
//
//  Where the game takes a construction crate.  A plot under construction shows its scaffold, and the scaffold is an actor the game's server opens: an AInteractableStateMachineBase of
//  the ServiceBuilding_Scaffolding Blueprints (the generic one, _1Wide, _Small, _VerySmall) with an InteractableComponent whose definition is ICD_Crate_Construction_Contribution (hold
//  interact 4.5 s: "Contribute to Construction"), and a node plot component that says which node, plot and building it belongs to.  A player with a construction crate on his back uses
//  it; the retail recordings (a delivery to a service plot of KalTorhum) hold the interact, the 4.5 s, ClientOnDoInteract and the crate's leaving, then ServerGetBuildingConstructionProgress.
//  The client does not draw these Blueprints from the town's replicator: it skips every layout asset whose class replicates and leaves it to the server.  So the scaffolds are made here.
//
//  The sites.  One actor for each scaffold the asset sets of a plot under construction list (world/node_layout_data.h site_assets): the small NodeXP project has one, a mayor's service
//  building up to eight.  They stand where the game's server puts them (checked against the two recorded ones to a tenth of a centimetre): the node record's place and yaw, then the plot's
//  transform, then the scaffold's own place in its asset definition.  Each is told which node, plot and building it serves, and what a use of it gives is the plot's.
//
//  Change tracking follows the town's scenery (world/node_scenery.h): tick() compares CityNodes::version() with the last it saw, and a node whose level or whose plots changed is selected again
//  and the registry made to match: the sites a plot no longer has (it is built, or the node left the level that shows it) go, the ones it has now come, the ones that did not change stay.
//  Nothing here reads a clock.
// ============================================================================
#pragma once

#include "protocol/emit/intrepid_netguid.h"
#include "world/actor_registry.h"
#include "world/city_nodes.h"
#include "world/node_layout_data.h"
#include "world/node_wire.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::worldd::world {

/// ICD_Crate_Construction_Contribution: the interactable definition of a scaffold, its player interaction (PID_CrateConstruction: 4.5 s, 400 cm, "Contribute to Construction") and the
/// action response that gives the crate (ServiceBuilding_CrateConstruction, EActionResponse::ContributeToConstruction).
inline constexpr int64_t kIcdConstructionContribution = 6064633984428539904LL;
inline constexpr int64_t kPidCrateConstruction = 6064633860520148994LL;
/// What the client says when a use is refused for want of a crate (the definition's FailMessage).
inline constexpr const char* kSiteNoCrateMessage = "You do not have a construction crate required to contribute to this construction project";

class BuildingSites {
public:
    struct Config {
        bool    enabled = true;
        uint8_t culture = 0;                  // Kaelar, as the town's scenery (world/node_scenery.h)
        uint8_t season = kSpring;
    };
    using Minter = std::function<protocol::emit::FIntrepidNetworkGUID()>;

    /// One scaffold in the world.
    struct Site {
        int64_t     node = 0;
        int64_t     plot = 0;
        int64_t     building = 0;    // the building under construction
        int         index = 0;       // among the scaffolds of its plot, in the data's order
        std::string path;            // the Blueprint class
        uint64_t    actor = 0;       // the registry's id (0: none)
        uint64_t    component = 0;   // its InteractableComponent's ObjectId: what a client's interaction names
        double      x = 0, y = 0, z = 0, yaw = 0;
        double      sx = 1, sy = 1, sz = 1;
        bool operator==(const Site& o) const {
            return node == o.node && plot == o.plot && building == o.building && index == o.index && path == o.path && x == o.x && y == o.y && z == o.z && yaw == o.yaw && sx == o.sx && sy == o.sy &&
                   sz == o.sz;
        }
    };

    /// All four must outlive this.  `mint` gives the actors' NetGUIDs (worldd's allocator).
    BuildingSites(ActorRegistry& registry, const CityNodes& nodes, const NodeWire& wire, const NodeLayoutData& data, Minter mint, Config config);

    /// Makes the sites of every node at its level now, once.  Returns the actors made.
    size_t start();
    /// Call every world tick: follows CityNodes::version() (cheap when nothing changed).  Returns the actors made or removed.
    size_t tick();

    /// The site whose actor is `actor` (null: none).  The pointer is valid until the next tick().
    const Site* find_by_actor(uint64_t actor) const;
    /// The sites of a node now (its scaffolds), by plot and index.
    std::vector<const Site*> sites_of(int64_t node) const;
    /// The plots of the node that have a site now, in the layout's order.
    std::vector<int64_t> plots_of(int64_t node) const;
    size_t actors() const { return by_actor_.size(); }
    uint64_t made() const { return made_; }
    uint64_t removed() const { return removed_; }
    const Config& config() const { return config_; }

    /// The scaffolds a node's plots under construction have at `level` (what tick() makes real); `actor` and `component` are 0.  For the log and the tests.
    std::vector<Site> select(const CityNodeInfo& info, int level) const;

private:
    struct Entry {
        int      rank = -1;
        int      level = -1;
        uint64_t plots_revision = 0;
        std::map<std::pair<int64_t, int>, Site> live;   // by (plot, index)
    };
    size_t apply(Entry& e, const CityNodeInfo& info, int level);
    bool   make(Site& s, const CityNodeInfo& info);
    void   remove(Site& s);

    ActorRegistry&                  registry_;
    const CityNodes&                nodes_;
    const NodeWire&                 wire_;
    const NodeLayoutData&           data_;
    Minter                          mint_;
    Config                          config_;
    std::map<int64_t, Entry>        entries_;       // by node guid
    std::map<uint64_t, std::pair<int64_t, std::pair<int64_t, int>>> by_actor_;   // actor -> (node, (plot, index))
    uint64_t                        seen_version_ = 0;
    uint64_t                        made_ = 0, removed_ = 0;
    bool                            started_ = false;
};

/// A scaffold's actor, ready for ActorRegistry::add: an AInteractableStateMachineBase of the Blueprint `site.path` at its place, with its InteractableComponent (the definition above, one
/// input) and its node plot component (the node, the plot and the building).  Sets site.component.  nullopt, with `error`, when the generated schemas lack a class.
std::optional<WorldActor> build_site_actor(BuildingSites::Site& site, const std::function<protocol::emit::FIntrepidNetworkGUID()>& mint, std::string& error);

}  // namespace aoc::worldd::world
