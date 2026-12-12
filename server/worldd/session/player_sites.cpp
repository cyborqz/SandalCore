// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_sites.cpp  (the building sites' scaffolds: where a construction crate is given)
//
//  A player with a construction crate on his back holds interact at a building site's scaffold (world/building_sites.h): the client sends ServerInteractWithInteractableComponent for its
//  InteractableComponent, the use is a 4.5 s channel (ICD_Crate_Construction_Contribution: PID_CrateConstruction's ChannelDuration; its reach 400 cm and tolerance 50 cm), and its end
//  gives the crate to the plot the scaffold belongs to: the server answers ClientOnDoInteract, the crate leaves his back, the plot takes it if it needs that kind, the gift is told to the
//  giver (the item feed, the chat line, the reward) and the plot's progress is sent.  Moving, another channel, an ability, a mount or a second interaction cancels the use; a use the plot
//  cannot take (no crate, a crate it does not need, nothing more needed, too far) changes nothing and tells the player why.
//
//  What the gift does is the plot's own rule (PlayerSession::contribute_carried, the one atomic store call of the node's side, the bags and the reward): this file only decides whether
//  the use is allowed and runs its time.  The channel's bar and montage are the client's, driven by the pawn's ChannelingData as a ground crate's pickup is (session/player_crates.cpp).
// ============================================================================
#include "session/player_session.h"

#include "content/content_db.h"
#include "session/player_session_util.h"
#include "world/building_sites.h"
#include "world/elections.h"
#include "world/node_buildings.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;
namespace nb = world::node_buildings;
using protocol::emit::FIntrepidNetworkGUID;

namespace {

/// The channel's own numbers when the data has no row for the definition (PID_CrateConstruction's: 4.5 s; ICD_Crate_Construction_Contribution's: reach 400 cm, tolerance 50 cm).
constexpr double kDefaultChannelSeconds = 4.5;
constexpr double kDefaultReachCm = 400.0, kDefaultToleranceCm = 50.0;
/// What the lag of a step or two may add to the reach before the server says no, and how far a character may drift while the bar runs.
constexpr double kReachSlackCm = 100.0;
constexpr double kDriftCm = 100.0;

constexpr uint32_t kChannelFlags = 6u, kChannelOverFlags = 0x106u;   // ChannelingData of an interaction's channel: running, then over (the same two forms a ground crate's pickup has)

repl::ChannelingData channeling_start(const FIntrepidNetworkGUID& target) {
    repl::ChannelingData d;
    d.target = target;
    d.flags = kChannelFlags;
    d.active = false;
    d.start_time = 0.0;
    d.timed = false;
    return d;
}

repl::ChannelingData channeling_over(const FIntrepidNetworkGUID& target) {
    repl::ChannelingData d = channeling_start(target);
    d.flags = kChannelOverFlags;
    return d;
}

const world::PlotInfo* plot_of(const std::vector<world::PlotInfo>& plots, int64_t plot) {
    for (const world::PlotInfo& p : plots) {
        if (p.plot == plot) return &p;
    }
    return nullptr;
}

}  // namespace

const char* PlayerSession::site_refusal(int64_t node, int64_t plot) const {
    const world::Elections* el = world_ ? world_->elections() : nullptr;
    if (!el) return "The construction cannot be given to now.";
    const std::vector<world::PlotInfo> plots = world_->node_plots(node);
    const world::PlotInfo* p = plot_of(plots, plot);
    if (!p) return "The construction site is gone.";
    static const world::NodeBuildings kNoBuildings;
    const world::NodeElection* e = el->node(node);
    const world::NodeBuildings& b = e ? e->buildings : kNoBuildings;
    if (nb::now_of(b, *p).state != world::kPlotUnderConstruction) return "The construction is finished.";
    if (nb::needs(b, *p).empty()) return "The construction has all it needs from players.";
    const svc::InventoryItem* crate = inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold);
    if (!crate) return world::kSiteNoCrateMessage;
    // the plot's own rule decides which crate it takes (an entry of its cost may name several kinds): ask it on a copy
    world::NodeElection trial = e ? *e : world::NodeElection{};
    if (nb::contribute(trial, *p, nb::CostList{{crate->item_record_id, 1}}, wall_ms()).empty()) return "The construction does not need that crate.";
    return nullptr;
}

void PlayerSession::cancel_site_use(Connection* conn, const char* why, const char* notice) {
    if (!site_channel_.active) return;
    const SiteChannel channel = site_channel_;
    site_channel_ = {};
    ++site_uses_cancelled_;
    if (conn && !finished_ && !failed_) {
        if (channel.actor_guid.ObjectId != 0) send_channeling(*conn, channeling_over(channel.actor_guid));
        if (notice) building_notice(*conn, notice);
    }
    spdlog::log(level_for(site_logged_, 60), "[nodes] {}: the use of the building site of plot {} of node {} is cancelled, nothing is given: {}", name(), channel.plot, channel.node, why);
}

void PlayerSession::on_site_interact(Connection& conn, const world::WorldActor& a, Clock::time_point now) {
    const auto ignore = [&](const std::string& why) {
        ++interact_ignored_;
        spdlog::log(level_for(site_logged_, 60), "[nodes] {}: a use of the building site {} is ignored: {}", name(), a.id, why);
    };
    if (finished_ || failed_ || dead_ || mounted()) return ignore("the character cannot interact right now");
    const world::BuildingSites* sites = world_ ? world_->building_sites() : nullptr;
    const world::BuildingSites::Site* site = sites ? sites->find_by_actor(a.id) : nullptr;
    if (!site || !view_) return ignore("it is no building site of this world");
    if (view_->state_of(a.id) != world::ClientState::Awake) return ignore("the client does not have that site open");
    if (site_channel_.active) {
        if (site_channel_.actor_id == a.id) return;   // (the same scaffold again: the use runs)
        cancel_site_use(&conn, "another scaffold was used");
    }
    if (gather_.node != 0 || foliage_.row != kNoInstance || quick_active() || fishing_.has_value() || sport_.has_value() || crate_channel_.active || prop_using_) return ignore("another channel is active");
    const int64_t node = site->node, plot = site->plot;
    // the definition's own numbers: its reach, its tolerance, its channel
    double reach = kDefaultReachCm, tolerance = kDefaultToleranceCm, seconds = kDefaultChannelSeconds;
    bool combat_ok = false;
    const content::ObjectData* objects = world_ ? world_->objects() : nullptr;
    if (objects) {
        const auto row = objects->interactables.find(world::kIcdConstructionContribution);
        if (row != objects->interactables.end()) {
            reach = row->second.radius;
            tolerance = row->second.tolerance;
            seconds = row->second.channel > 0.05 ? row->second.channel : kDefaultChannelSeconds;
            combat_ok = row->second.allow_combat;
        }
    }
    if (!within_budget(vendor_budget_, "a building site", now) || !room_for(24)) return;
    const GoodPosition at = checker_.good();
    const double distance = std::hypot(a.x - at.x, a.y - at.y);
    // a refusal changes nothing and is told: what the player cannot see on his own is told in a chat line
    const auto refuse = [&](const char* notice, const std::string& why) {
        ++site_uses_refused_;
        building_notice(conn, notice);
        spdlog::info("[nodes] {}: the use of the building site of plot {} of node {} is refused: {}", name(), plot, node, why);
    };
    if (distance > reach + tolerance + kReachSlackCm) {
        return refuse("You are too far from the construction site.", "it is " + std::to_string(static_cast<int>(distance)) + " cm away (its reach is " + std::to_string(static_cast<int>(reach + tolerance)) + " cm)");
    }
    if (combat_flag_ && !combat_ok) return refuse("You cannot contribute to a construction while in combat.", "the character is in combat");
    if (const char* why = site_refusal(node, plot)) {
        const svc::InventoryItem* crate = inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold);
        return refuse(why, crate ? "the crate (item " + std::to_string(crate->item_record_id) + ") is not taken: " + why : std::string("no crate on the back: ") + why);
    }
    break_stealth_for_action(conn, now);
    const svc::InventoryItem* crate = inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold);
    site_channel_.active = true;
    site_channel_.actor_id = a.id;
    site_channel_.node = node;
    site_channel_.plot = plot;
    site_channel_.crate_item = crate ? crate->item_record_id : 0;
    site_channel_.actor_guid = a.actor.guid;
    site_channel_.end = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
    site_channel_.start_x = at.x;
    site_channel_.start_y = at.y;
    ++site_uses_started_;
    send_channeling(conn, channeling_start(a.actor.guid));
    spdlog::log(level_for(site_logged_, 60), "[nodes] {}: starts to give a crate (item {}) to the building site of plot {} of node {}, {:.0f} cm from its scaffold: {:.1f} s", name(), site_channel_.crate_item, plot,
                node, distance, seconds);
}

void PlayerSession::run_sites(Connection& conn, Clock::time_point now) {
    if (!site_channel_.active) return;
    if (finished_ || failed_) {
        site_channel_ = {};
        return;
    }
    if (dead_) return cancel_site_use(&conn, "the player died");
    if (mounted()) return cancel_site_use(&conn, "the player mounted");
    if (gather_.node != 0 || foliage_.row != kNoInstance || quick_active() || fishing_.has_value() || sport_.has_value() || crate_channel_.active || prop_using_) return cancel_site_use(&conn, "another channel started");
    if (bags_commit_pending() || world_bags_saving() || !mail_claim_in_flight_.empty() || !market_pending_.empty() || node_bags_in_flight()) return cancel_site_use(&conn, "another inventory action started");
    const GoodPosition at = checker_.good();
    if (std::hypot(at.x - site_channel_.start_x, at.y - site_channel_.start_y) > kDriftCm) {
        return cancel_site_use(&conn, "the player moved", "The work on the construction site was interrupted.");
    }
    const world::BuildingSites* sites = world_ ? world_->building_sites() : nullptr;
    const world::BuildingSites::Site* site = sites ? sites->find_by_actor(site_channel_.actor_id) : nullptr;
    const world::WorldActor* a = registry_ ? registry_->find(site_channel_.actor_id) : nullptr;
    if (!site || !a) return cancel_site_use(&conn, "the site is gone", "The construction site is gone.");
    const svc::InventoryItem* crate = inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold);
    if (!crate || crate->item_record_id != site_channel_.crate_item) return cancel_site_use(&conn, "the crate left the character's back", world::kSiteNoCrateMessage);
    if (now < site_channel_.end) return;
    if (!room_for(24)) return;   // (the answer waits for room: the channel is over, the next tick gives it)

    // the channel is over: the object answers, then the plot is offered the crate
    const SiteChannel channel = site_channel_;
    site_channel_ = {};
    ++site_uses_finished_;
    send_channeling(conn, channeling_over(channel.actor_guid));
    const FIntrepidNetworkGUID component = component_guid_of(*a, a->npc.interact_component);
    const FIntrepidNetworkGUID actor = a->actor.guid;
    queue("ClientOnDoInteract", [component, actor](bootstrap::PlayerBootstrap& pb) { return pb.interact_done(component, actor); }, conn, /*must_build=*/true);
    if (const char* why = site_refusal(channel.node, channel.plot)) {   // (the plot took what it needed from another player while the bar ran)
        ++site_uses_refused_;
        building_notice(conn, why);
        spdlog::info("[nodes] {}: the crate (item {}) is not given to the building site of plot {} of node {}: {}", name(), channel.crate_item, channel.plot, channel.node, why);
        return;
    }
    const int64_t units = contribute_carried(conn, channel.node, channel.plot, /*bag=*/false, now);
    if (units == 0) {
        ++site_uses_refused_;
        building_notice(conn, "The construction did not take the crate.");
        spdlog::info("[nodes] {}: the crate (item {}) is not given to the building site of plot {} of node {}: the plot took nothing", name(), channel.crate_item, channel.plot, channel.node);
        return;
    }
    spdlog::info("[nodes] {}: gives the crate (item {}) to the building site of plot {} of node {} at its scaffold", name(), channel.crate_item, channel.plot, channel.node);
}

}}  // namespace aoc::worldd
