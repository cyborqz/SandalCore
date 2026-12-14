// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_crates.cpp
//
//  PlayerSession side of ground crates:
//    - General_DropCrate -> async atomic DropWorldCrate -> clear Equipment slot 53
//      (MoveSpeedMult 1.0, CurrentEffects delete, AppearanceIDs) + spawn AAoCCargoActor
//    - ServerInteractWithInteractableComponent on ActorKind::Crate -> validate range,
//      empty slot 53, and 10-second dropper lock -> 1.0 s pickup channel -> async
//      atomic PickupWorldCrate -> despawn actor + restore exact preserved crate in slot 53
//    - Logout/relog persistence barrier and orphan settlement on disconnect
// ============================================================================
#include "session/player_session.h"

#include "items/inventory.h"
#include "session/pile_ground.h"
#include "session/player_session_util.h"
#include "session/player_world.h"
#include "world/ground_crates.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;
using protocol::emit::FIntrepidNetworkGUID;

namespace {

constexpr uint32_t kCrateChannelFlags = 6u;
constexpr uint32_t kCrateChannelOverFlags = 0x106u;

repl::ChannelingData crate_channeling_start(const FIntrepidNetworkGUID& target) {
    repl::ChannelingData d;
    d.target = target;
    d.flags = kCrateChannelFlags;
    d.active = false;
    d.start_time = 0.0;
    d.timed = false;
    return d;
}

repl::ChannelingData crate_channeling_over(const FIntrepidNetworkGUID& target) {
    repl::ChannelingData d;
    d.target = target;
    d.flags = kCrateChannelOverFlags;
    d.active = false;
    d.start_time = 0.0;
    d.timed = false;
    return d;
}

}  // namespace

bool PlayerSession::crate_op_pending() const {
    return crate_pending_.has_value() || crate_left_in_flight_ || crate_undecided_;
}

bool PlayerSession::bags_commit_pending() const {
    return trade_commit_pending() || trade_undecided_ || crate_op_pending() || guild_war_declare_pending();
}

bool PlayerSession::world_bags_saving() const {
    return world_ && (world_->trade_saving(character_id_) || world_->crate_saving(character_id_) || world_->guild_war_saving(character_id_));
}

const char* PlayerSession::bags_commit_refusal() const {
    if (trade_commit_pending() || trade_undecided_ || (world_ && world_->trade_saving(character_id_))) {
        return "a player trade commit is in progress";
    }
    if (guild_war_declare_pending() || (world_ && world_->guild_war_saving(character_id_))) {
        return "a guild war declaration is in progress";
    }
    return "a ground crate commit is in progress";
}

const char* PlayerSession::bags_committing_reason() const {
    if (trade_commit_pending() || trade_undecided_ || (world_ && world_->trade_saving(character_id_))) {
        return "a player trade is committing";
    }
    if (guild_war_declare_pending() || (world_ && world_->guild_war_saving(character_id_))) {
        return "a guild war declaration is committing";
    }
    return "a ground crate is committing";
}

bool PlayerSession::bags_drifted_since(const svc::CrateBagsSnapshot& before) const {
    return inventory_.items() != before.items ||
           wallet_.entries() != before.wallet ||
           jobs_ != before.jobs ||
           taught_ != before.known_recipes ||
           wh_storage_.rows() != before.warehouse;
}

bool PlayerSession::crate_defers_hand_over(const char* why, bool periodic) {
    (void)why;
    (void)periodic;
    if (crate_undecided_) return true;
    if (crate_op_pending()) {
        crate_bag_held_ = true;
        inventory_dirty_ = true;
        return true;
    }
    return false;
}

int64_t PlayerSession::crate_now_ms() const {
    if (world_ && world_->has_wall_clock_for_test()) return world_->wall_now_ms();
    return wall_ms();
}

svc::CrateBagsSnapshot PlayerSession::capture_crate_bags(const items::Inventory& inv, bool with_effects) const {
    svc::CrateBagsSnapshot snap;
    snap.items = inv.items();
    snap.wallet = wallet_.entries();
    snap.jobs = jobs_;
    snap.known_recipes = taught_;
    snap.warehouse = wh_storage_.rows();
    if (with_effects) {
        snap.effects = effects_for_save();
        snap.replace_effects = true;
    }
    return snap;
}

void PlayerSession::cancel_crate_pickup(Connection* conn, const char* why) {
    cancel_site_use(conn, why);   // (every place that ends a crate's channel ends the use of a building site's scaffold too: an ability, a death, a sit, a mount, the client's interrupt)
    if (!crate_channel_.active) return;
    const std::string guid = crate_channel_.crate_guid;
    const FIntrepidNetworkGUID target = crate_channel_.actor_guid;
    crate_channel_ = {};
    ++crate_pickups_cancelled_;
    if (conn && !finished_ && !failed_ && target.ObjectId != 0) {
        send_channeling(*conn, crate_channeling_over(target));
    }
    spdlog::log(level_for(crate_logged_, 40), "[crates] {}: pickup channel for crate {} cancelled: {}", name(), guid, why);
}

void PlayerSession::leave_crates(const char* why) {
    cancel_crate_pickup(nullptr, why);
    if (!crate_pending_) return;

    PendingCrateOp op = std::move(*crate_pending_);
    crate_pending_.reset();
    crate_left_in_flight_ = true;

    if (world_ && world_->ground_crates()) {
        world::OrphanCrateOp orphan;
        orphan.ticket = op.ticket;
        orphan.kind = op.kind;
        orphan.character_id = character_id_;
        orphan.crate = std::move(op.crate);
        orphan.before_bags = std::move(op.before_bags);
        orphan.save_before_on_refusal = op.save_before_on_refusal || crate_bag_held_;
        world_->ground_crates()->adopt_orphan(std::move(orphan));
        spdlog::info("[crates] {}: left {} for crate {} in flight on disconnect ({})", name(),
                     op.kind == world::CrateJobKind::Drop ? "drop" : "pickup", orphan.crate.crate_guid, why);
    }
}

void PlayerSession::commit_crate_drop_local(Connection& conn, const svc::WorldCrate& crate, Clock::time_point now,
                                            bool from_db, bool drifted, bool saved_effects, bool saved_effects_non_empty) {
    items::Outcome o = inventory_.remove_cargo(crate.crate_guid);
    if (!o.ok) {
        spdlog::warn("[crates] {}: remove_cargo failed after drop commit for {}: {}", name(), crate.crate_guid, o.refusal);
        return;
    }
    for (items::Event& ev : o.events) ev.instigated = false;
    apply_outcome(conn, o, "a crate was dropped", /*with_toasts=*/false);
    if (from_db) {
        crate_bag_held_ = false;
        if (!drifted) {
            inventory_dirty_ = false;
            inventory_changed_ = false;
        } else {
            inventory_dirty_ = true;
            inventory_changed_ = true;
        }
        if (saved_effects) {
            if (pipeline_ && effects_restored_) effects_saved_sig_ = pipeline_->kept_signature();
            if (saved_effects_non_empty) effects_stored_ = true;
        }
    }
    if (world_ && world_->ground_crates()) {
        std::string err;
        const uint64_t actor_id = world_->ground_crates()->spawn(crate, crate_now_ms(), err);
        if (actor_id == 0) {
            spdlog::warn("[crates] {}: dropped crate {} committed but failed to spawn actor: {}", name(), crate.crate_guid, err);
        } else {
            spdlog::log(level_for(crate_logged_, 40), "[crates] {}: dropped crate {} on the ground (actor {}, cargo record {}, at {:.0f}, {:.0f}, {:.0f})",
                        name(), crate.crate_guid, actor_id, crate.crate_record_id, crate.x, crate.y, crate.z);
        }
    }
    ++crate_drops_committed_;
    (void)now;
}

void PlayerSession::commit_crate_pickup_local(Connection& conn, const svc::WorldCrate& crate,
                                              Clock::time_point now, bool from_db, bool drifted,
                                              bool saved_effects, bool saved_effects_non_empty) {
    if (world_ && world_->ground_crates()) {
        world_->ground_crates()->despawn(crate.crate_guid);
    }
    const svc::InventoryItem item = world::inventory_item_of_crate(crate);
    items::Outcome o = inventory_.grant_cargo(item, item_catalog());
    if (!o.ok) o = inventory_.restore_cargo(item);
    if (!o.ok) {
        spdlog::warn("[crates] {}: failed to place picked-up crate {} into cargo slot: {}", name(), crate.crate_guid, o.refusal);
        return;
    }
    apply_outcome(conn, o, "a crate was picked up", /*with_toasts=*/true);
    if (from_db) {
        crate_bag_held_ = false;
        if (!drifted) {
            inventory_dirty_ = false;
            inventory_changed_ = false;
        } else {
            inventory_dirty_ = true;
            inventory_changed_ = true;
        }
        if (saved_effects) {
            if (pipeline_ && effects_restored_) effects_saved_sig_ = pipeline_->kept_signature();
            if (saved_effects_non_empty) effects_stored_ = true;
        }
    }
    ++crate_pickups_committed_;
    spdlog::log(level_for(crate_logged_, 40), "[crates] {}: picked up ground crate {} (record {}, quality {})",
                name(), crate.crate_guid, crate.item_record_id, crate.quality);
    (void)now;
}

void PlayerSession::drop_crate(Connection& conn, Clock::time_point now) {
    if (finished_ || failed_ || dead_ || !world_ || !world_->ground_crates()) return;
    if (bags_commit_pending() || !mail_claim_in_flight_.empty() ||
        !market_pending_.empty() || !market_queue_.empty() || node_bags_in_flight()) {
        return;
    }
    if (world_bags_saving() || world_->market_saving(character_id_) ||
        world_->mail_claim_open(character_id_) || world_->login_pending(character_id_)) {
        return;
    }
    const svc::InventoryItem* crate = inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold);
    if (!crate || !room_for(8)) return;

    const GoodPosition at = checker_.good();
    if (mounted() || at.movement_mode != repl::kMoveWalking) {
        spdlog::info("[crates] {}: General_DropCrate: the crate stays on the back ({})", name(),
                     mounted() ? "the character is mounted" : "the character is not on the ground");
        return;
    }

    const int64_t now_ms = crate_now_ms();
    const auto& cg = pb_.setup().character_guid;
    const double ground_z = pile_ground(*world_, at.x, at.y, at.z);

    svc::WorldCrate wc;
    wc.crate_guid = crate->instance_guid;
    wc.item_record_id = crate->item_record_id;
    wc.crate_record_id = world_->crate_record_for_item(crate->item_record_id);
    wc.quality = crate->quality;
    wc.durability = crate->durability;
    wc.created_at_ms = crate->created_at_ms >= 1000 ? crate->created_at_ms : std::max<int64_t>(1000, now_ms);
    const int64_t fallback_node = citizenship_node_at(at.x, at.y).first;
    wc.origin_node_id = crate->origin_node_id > 0 ? crate->origin_node_id : (fallback_node > 0 ? fallback_node : 0);
    wc.custom_data = crate->custom_data;
    wc.dropper_character_id = character_id_;
    wc.dropper_guid = items::guid_hex(repl::GuidValue{cg[0], cg[1], cg[2], cg[3]});
    wc.x = at.x;
    wc.y = at.y;
    wc.z = ground_z;
    wc.yaw = static_cast<float>(at.yaw_degrees);
    wc.dropped_at_ms = now_ms;
    wc.public_at_ms = now_ms + world::kDropperLockMs;
    wc.expires_at_ms = now_ms + world::kCrateLifespanMs;

    items::Inventory after_inv = inventory_;
    const items::Outcome planned = after_inv.remove_cargo(wc.crate_guid);
    if (!planned.ok) return;

    world::CrateJobs* jobs = world_->ground_crates()->jobs();
    if (!sink_ || !jobs) {
        commit_crate_drop_local(conn, wc, now, /*from_db=*/false, /*drifted=*/false, /*saved_effects=*/false, /*saved_effects_non_empty=*/false);
        return;
    }

    const bool save_effects = effects_unsaved() || effects_to_settle();
    svc::DropWorldCrateRequest req;
    req.character_id = character_id_;
    req.crate = wc;
    req.bags = capture_crate_bags(after_inv, save_effects);
    const bool effects_non_empty = save_effects && !req.bags.effects.empty();

    PendingCrateOp pending;
    pending.kind = world::CrateJobKind::Drop;
    pending.crate = wc;
    pending.before_bags = capture_crate_bags(inventory_, /*with_effects=*/true);
    pending.save_before_on_refusal = inventory_changed_ || inventory_dirty_ || crate_bag_held_ || save_effects;
    pending.saved_effects = save_effects;
    pending.saved_effects_non_empty = effects_non_empty;

    const uint64_t ticket = jobs->submit_drop(std::move(req), sink_);
    if (ticket == 0) {
        say(conn, "You cannot drop that crate right now.", now);
        return;
    }
    pending.ticket = ticket;
    crate_pending_ = std::move(pending);
}

void PlayerSession::on_crate_interact(Connection& conn, const world::WorldActor& actor, Clock::time_point now) {
    const auto ignore = [&](const std::string& why) {
        ++interact_ignored_;
        spdlog::log(level_for(crate_logged_, 40), "[crates] {}: interact with crate actor {} ignored: {}", name(), actor.id, why);
    };
    if (finished_ || failed_ || dead_ || mounted()) return ignore("character cannot interact right now");
    if (!world_ || !world_->ground_crates() || !view_) return ignore("world has no ground crates");
    if (view_->state_of(actor.id) != world::ClientState::Awake) return ignore("client does not have that crate open");
    if (bags_commit_pending() || !mail_claim_in_flight_.empty() ||
        !market_pending_.empty() || !market_queue_.empty() || node_bags_in_flight()) {
        return ignore("another inventory action is in flight");
    }
    if (gather_.node != 0 || foliage_.row != kNoInstance || quick_active() || fishing_.has_value() || sport_.has_value()) {
        return ignore("another channel is active");
    }
    if (world_bags_saving() || world_->market_saving(character_id_) ||
        world_->mail_claim_open(character_id_) || world_->login_pending(character_id_)) {
        return ignore("character writes are still pending");
    }

    const world::GroundCrateEntry* entry = world_->ground_crates()->find_by_actor(actor.id);
    if (!entry) return ignore("the crate is no longer on the ground");

    const GoodPosition at = checker_.good();
    const double distance = std::hypot(actor.x - at.x, actor.y - at.y);
    if (distance > world::kPickupRangeCm) {
        return ignore("crate is " + std::to_string(static_cast<int>(distance)) + " cm away (max 210 cm)");
    }

    const int64_t now_ms = crate_now_ms();
    if (now_ms >= entry->crate.expires_at_ms) return ignore("the crate has expired");
    if (entry->claiming) return ignore("the crate is already being picked up");

    if (inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold) != nullptr) {
        say(conn, world::kCargoFullCallout, now);
        return ignore("already carrying a crate");
    }

    if (now_ms < entry->crate.public_at_ms && character_id_ != entry->crate.dropper_character_id) {
        say(conn, world::kCargoLockedCallout, now);
        return ignore("crate is locked to its dropper");
    }

    if (crate_channel_.active) {
        if (crate_channel_.actor_id == actor.id) return;
        cancel_crate_pickup(&conn, "started picking up another crate");
    }
    if (!room_for(4)) return;

    break_stealth_for_action(conn, now);
    crate_channel_.active = true;
    crate_channel_.actor_id = actor.id;
    crate_channel_.crate_guid = entry->crate.crate_guid;
    crate_channel_.actor_guid = actor.actor.guid;
    crate_channel_.interactable_guid = component_guid_of(actor, actor.npc.interact_component);
    crate_channel_.started = now;
    crate_channel_.end = now + world::kPickupChannelDuration;
    crate_channel_.start_x = at.x;
    crate_channel_.start_y = at.y;
    ++crate_pickups_started_;
    send_channeling(conn, crate_channeling_start(actor.actor.guid));
    spdlog::log(level_for(crate_logged_, 40), "[crates] {}: started 1.0 s pickup channel for crate {} (actor {}, {:.0f} cm away)",
                name(), entry->crate.crate_guid, actor.id, distance);
}

void PlayerSession::run_crates(Connection& conn, Clock::time_point now) {
    if (finished_ || failed_ || !world_ || !world_->ground_crates()) return;

    // 1. Poll any in-flight async DropWorldCrate or PickupWorldCrate RPC.
    if (crate_pending_) {
        world::CrateJobs* jobs = world_->ground_crates()->jobs();
        world::CrateJobAnswer answer;
        if (!jobs || !jobs->take(crate_pending_->ticket, answer)) return;

        PendingCrateOp op = std::move(*crate_pending_);
        crate_pending_.reset();

        if (op.kind == world::CrateJobKind::Drop) {
            if (answer.status == svc::CallStatus::Ok) {
                const bool drifted = crate_bag_held_ || bags_drifted_since(op.before_bags);
                commit_crate_drop_local(conn, op.crate, now, /*from_db=*/true, drifted, op.saved_effects, op.saved_effects_non_empty);
                jobs->release(character_id_);
                if (drifted) hand_over_inventory("post-crate drop bag update", /*periodic=*/false);
            } else if (answer.undecided) {
                crate_undecided_ = true;
                crate_bag_held_ = false;
                jobs->release(character_id_);
                fail("ground crate drop status is undecided");
            } else {
                const bool need_save = crate_bag_held_ || op.save_before_on_refusal || inventory_dirty_ ||
                                       inventory_changed_ || effects_unsaved() || effects_to_settle();
                crate_bag_held_ = false;
                jobs->release(character_id_);
                say(conn, "Could not drop crate. Please try again.", now);
                spdlog::warn("[crates] {}: DropWorldCrate refused for {} ({}: {})",
                             name(), op.crate.crate_guid, svc::call_status_name(answer.status), answer.reason);
                if (need_save) hand_over_inventory("ground crate drop refused", /*periodic=*/false);
            }
            return;
        }

        // Pickup answer.
        if (answer.status == svc::CallStatus::Ok && answer.pickup_outcome == svc::WorldCratePickupOutcome::Ok) {
            const svc::WorldCrate picked = answer.picked_crate.value_or(op.crate);
            const bool drifted = crate_bag_held_ || bags_drifted_since(op.before_bags);
            commit_crate_pickup_local(conn, picked, now, /*from_db=*/true, drifted,
                                      op.saved_effects, op.saved_effects_non_empty);
            jobs->release(character_id_);
            if (drifted) hand_over_inventory("post-crate pickup bag update", /*periodic=*/false);
        } else if (answer.undecided) {
            world_->ground_crates()->end_claim(op.crate.crate_guid, character_id_);
            crate_undecided_ = true;
            crate_bag_held_ = false;
            jobs->release(character_id_);
            fail("ground crate pickup status is undecided");
        } else {
            world_->ground_crates()->end_claim(op.crate.crate_guid, character_id_);
            const bool need_save = crate_bag_held_ || op.save_before_on_refusal || inventory_dirty_ ||
                                   inventory_changed_ || effects_unsaved() || effects_to_settle();
            crate_bag_held_ = false;
            jobs->release(character_id_);

            if (answer.status == svc::CallStatus::Ok) {
                switch (answer.pickup_outcome) {
                case svc::WorldCratePickupOutcome::NotFound:
                case svc::WorldCratePickupOutcome::Expired:
                    world_->ground_crates()->despawn(op.crate.crate_guid);
                    say(conn, "That crate is no longer available.", now);
                    break;
                case svc::WorldCratePickupOutcome::LockedToDropper:
                    say(conn, world::kCargoLockedCallout, now);
                    break;
                case svc::WorldCratePickupOutcome::Conflict:
                    say(conn, world::kCargoFullCallout, now);
                    break;
                default:
                    say(conn, "Could not pick up crate. Please try again.", now);
                    break;
                }
            } else {
                say(conn, "Could not pick up crate. Please try again.", now);
            }
            spdlog::log(level_for(crate_logged_, 40), "[crates] {}: PickupWorldCrate did not claim {} (status={}, outcome={}, reason={})",
                        name(), op.crate.crate_guid, svc::call_status_name(answer.status),
                        static_cast<int>(answer.pickup_outcome), answer.reason);
            if (need_save) hand_over_inventory("ground crate pickup refused", /*periodic=*/false);
        }
        return;
    }

    // 2. Drive any active 1.0 s pickup channel.
    if (!crate_channel_.active) return;

    if (dead_) return cancel_crate_pickup(&conn, "player died");
    if (mounted()) return cancel_crate_pickup(&conn, "player mounted");
    if (gather_.node != 0 || foliage_.row != kNoInstance || quick_active() || fishing_.has_value() || sport_.has_value()) {
        return cancel_crate_pickup(&conn, "another channel started");
    }
    if (trade_commit_pending() || trade_undecided_ || guild_war_declare_pending() || world_bags_saving() || !mail_claim_in_flight_.empty() || !market_pending_.empty() || node_bags_in_flight()) {
        return cancel_crate_pickup(&conn, "another inventory action started");
    }
    if (inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold) != nullptr) {
        return cancel_crate_pickup(&conn, "cargo slot is now occupied");
    }
    const GoodPosition at = checker_.good();
    if (std::hypot(at.x - crate_channel_.start_x, at.y - crate_channel_.start_y) > world::kPickupChannelDriftCm) {
        return cancel_crate_pickup(&conn, "player moved");
    }

    const world::GroundCrateEntry* entry = world_->ground_crates()->find_by_guid(crate_channel_.crate_guid);
    if (!entry || entry->actor_id != crate_channel_.actor_id) {
        return cancel_crate_pickup(&conn, "crate is gone");
    }
    if (entry->claiming) {
        say(conn, "That crate is no longer available.", now);
        return cancel_crate_pickup(&conn, "crate is already being claimed");
    }
    const int64_t now_ms = crate_now_ms();
    if (now_ms >= entry->crate.expires_at_ms) return cancel_crate_pickup(&conn, "crate expired");
    if (now_ms < entry->crate.public_at_ms && character_id_ != entry->crate.dropper_character_id) {
        return cancel_crate_pickup(&conn, "crate is locked to its dropper");
    }
    if (std::hypot(entry->crate.x - at.x, entry->crate.y - at.y) > world::kPickupRangeCm) {
        return cancel_crate_pickup(&conn, "crate is out of range");
    }

    if (now < crate_channel_.end) return;

    // Channel completed: capture target info, clear channel and ChannelingData, claim locally, and fire async PickupWorldCrate.
    const svc::WorldCrate target = entry->crate;
    const FIntrepidNetworkGUID actor_guid = crate_channel_.actor_guid;
    crate_channel_ = {};
    if (actor_guid.ObjectId != 0) {
        send_channeling(conn, crate_channeling_over(actor_guid));
    }

    if (!world_->ground_crates()->try_begin_claim(target.crate_guid, character_id_)) {
        say(conn, "That crate is no longer available.", now);
        return;
    }

    const svc::InventoryItem item = world::inventory_item_of_crate(target);
    items::Inventory after_inv = inventory_;
    items::Outcome planned = after_inv.grant_cargo(item, item_catalog());
    if (!planned.ok) planned = after_inv.restore_cargo(item);
    if (!planned.ok) {
        world_->ground_crates()->end_claim(target.crate_guid, character_id_);
        say(conn, world::kCargoFullCallout, now);
        return;
    }

    world::CrateJobs* jobs = world_->ground_crates()->jobs();
    if (!sink_ || !jobs) {
        commit_crate_pickup_local(conn, target, now, /*from_db=*/false, /*drifted=*/false,
                                  /*saved_effects=*/false, /*saved_effects_non_empty=*/false);
        return;
    }

    const bool save_effects = effects_unsaved() || effects_to_settle();
    const bool save_before = inventory_changed_ || inventory_dirty_ || crate_bag_held_ || save_effects;
    // Flush any unsaved pre-pickup bag mutations (e.g. clearing an earlier crate from slot 53)
    // before setting crate_pending_, so CharacterSaver drains them prior to PickupWorldCrate's DB check.
    if (inventory_dirty_ || inventory_changed_) {
        hand_over_inventory("flush before crate pickup", /*periodic=*/false);
    }

    svc::PickupWorldCrateRequest req;
    req.character_id = character_id_;
    req.crate_guid = target.crate_guid;
    req.now_ms = now_ms;
    req.bags = capture_crate_bags(after_inv, save_effects);
    const bool effects_non_empty = save_effects && !req.bags.effects.empty();

    PendingCrateOp pending;
    pending.kind = world::CrateJobKind::Pickup;
    pending.crate = target;
    pending.before_bags = capture_crate_bags(inventory_, /*with_effects=*/true);
    pending.save_before_on_refusal = save_before;
    pending.saved_effects = save_effects;
    pending.saved_effects_non_empty = effects_non_empty;

    const uint64_t ticket = jobs->submit_pickup(std::move(req), sink_);
    if (ticket == 0) {
        world_->ground_crates()->end_claim(target.crate_guid, character_id_);
        say(conn, "You cannot pick up that crate right now.", now);
        return;
    }
    pending.ticket = ticket;
    crate_pending_ = std::move(pending);
}

}}  // namespace aoc::worldd
